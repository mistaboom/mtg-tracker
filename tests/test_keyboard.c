#include <assert.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include "keyboard.h"

static void assert_next_keys(const matches_t *matches, const char *expected)
{
    for (int c = 0; c < 128; ++c)
        assert(matches->next[c] == (c != 0 && strchr(expected, c) != NULL));
}

static void check_branches(void)
{
    const vocabulary_t entries[] = {
        {"Menace", VOC_ABILITY | VOC_CREATURE_ABILITY}, {"Merfolk", VOC_CREATURE},
        {"Goblin", VOC_CREATURE}, {"Goblin Warrior", VOC_CREATURE}, {"Meadow", VOC_QUANTITY}
    };
    keyboard_pool_t names = keyboard_names();
    names.entries = entries;
    names.count = sizeof(entries) / sizeof(*entries);
    keyboard_t k = {.pool = names};
    matches_t m;
    keyboard_search(&k, &m);
    for (int c = 0; c < 128; ++c) assert(m.next[c] == (c == 'm' || c == 'g'));
    assert(m.total == 4 && m.page[1] == &entries[2]);
    k.offset = MATCH_PAGE;
    keyboard_search(&k, &m);
    assert(m.page[0] == &entries[3] && m.page[1] == &entries[4]);
    assert(!keyboard_type(&k, 'F') && k.offset == MATCH_PAGE);
    assert(keyboard_type(&k, 'M') && !strcmp(k.typed, "Me"));
    keyboard_search(&k, &m);
    assert(m.total == 2 && k.offset == 0);
    for (int c = 0; c < 128; ++c) assert(m.next[c] == (c == 'r' || c == 'a'));
    assert(!keyboard_type(&k, 'N'));
    assert(keyboard_type(&k, 'R') && k.preview == &entries[1]);
    keyboard_back(&k);
    assert(!k.preview && !strcmp(k.typed, "Me"));
    keyboard_back(&k);
    keyboard_back(&k);
    assert(keyboard_type(&k, 'G') && !strcmp(k.typed, "Goblin"));
    keyboard_search(&k, &m);
    assert(!k.preview && m.total == 2 && m.page[0] == &entries[2] && m.next[' ']);
    assert(keyboard_type(&k, ' ') && k.preview == &entries[3]);
    keyboard_back(&k);
    assert(!strcmp(k.typed, "Goblin"));

    k = (keyboard_t){.pool = keyboard_abilities(true)};
    k.pool.entries = entries;
    k.pool.count = names.count;
    keyboard_search(&k, &m);
    assert(m.total == 1 && m.next['m'] && !m.next['g'] && m.page[0] == &entries[0]);
    assert(keyboard_type(&k, 'M') && k.preview == &entries[0]);
}

static void check_completion_and_erase(void)
{
    const vocabulary_t entries[] = {
        {"Ever-Stone Guard", VOC_CREATURE}, {"Ever-Stone Guardian", VOC_CREATURE},
        {"Ever-Stone Guide", VOC_CREATURE}, {"Ever-Steel", VOC_CREATURE},
        {"Ever-Spark", VOC_ABILITY}
    };
    keyboard_t k = {.pool = keyboard_names(), .offset = MATCH_PAGE};
    k.pool.entries = entries;
    k.pool.count = sizeof(entries) / sizeof(*entries);
    matches_t matches;
    keyboard_search(&k, &matches);
    assert(matches.total == 4 && matches.page[0] == &entries[2]);
    assert(matches.common_length == strlen("Ever-St"));
    // Later pages constrain the prefix. An excluded ability doesn't.
    assert(keyboard_type(&k, 'E') && !strcmp(k.typed, "Ever-St") && k.offset == 0);
    assert(keyboard_type(&k, 'O') && !strcmp(k.typed, "Ever-Stone Gu"));
    assert(keyboard_type(&k, 'A') && !strcmp(k.typed, "Ever-Stone Guard"));
    keyboard_search(&k, &matches);
    assert(!k.preview && matches.page[0] == &entries[0] && matches.next['i']);
    assert(keyboard_type(&k, 'I') && k.preview == &entries[1]);
    // Undo the unique preview, then undo each automated and manual step in turn.
    const struct { const char *prefix, *keys; } steps[] = {
        {"Ever-Stone Guard", "i"}, {"Ever-Stone Gua", "r"}, {"Ever-Stone Gu", "ai"},
        {"Ever-Sto", "n"}, {"Ever-St", "oe"}, {"E", "v"}, {"", "e"}
    };
    for (size_t i = 0; i < sizeof(steps) / sizeof(*steps); ++i) {
        keyboard_back(&k);
        assert(!k.preview && !strcmp(k.typed, steps[i].prefix));
        do {
            keyboard_search(&k, &matches);
            assert(matches.total);
            assert_next_keys(&matches, steps[i].keys);
            k.offset += MATCH_PAGE;
        } while (k.offset < matches.total);
    }

    k = (keyboard_t){.pool = keyboard_names()};
    assert(keyboard_type(&k, 'G') && keyboard_type(&k, 'O') && keyboard_type(&k, 'B'));
    assert(!strcmp(k.typed, "Goblin") && !k.preview);
    k.offset = MATCH_PAGE;
    assert(!keyboard_type(&k, 'Z') && k.offset == MATCH_PAGE);
    keyboard_back(&k);
    assert(!strcmp(k.typed, "Gob") && k.offset == 0);
    keyboard_search(&k, &matches);
    assert_next_keys(&matches, "l");
    assert(keyboard_type(&k, 'L') && !strcmp(k.typed, "Goblin"));
    keyboard_back(&k);
    assert(!strcmp(k.typed, "Gobl"));
    keyboard_back(&k);
    assert(!strcmp(k.typed, "Gob"));
}

static void check_actions(void)
{
    keyboard_pool_t names = keyboard_names(), paper = keyboard_abilities(false), creature = keyboard_abilities(true);
    assert(keyboard_actions_for_name(names, "TrEaSuRe") == VOC_QUANTITY);
    assert(keyboard_actions_for_name(names, "Goblin Warrior") == VOC_CREATURE);
    assert(keyboard_actions_for_name(names, "Angel") == (VOC_CREATURE | VOC_QUANTITY));
    assert(!keyboard_actions_for_name(names, "Flying"));
    assert(!keyboard_actions_for_name(creature, "Treasure"));
    assert(!keyboard_actions_for_name(creature, "Poison"));
    assert(!keyboard_actions_for_name(creature, "Equip"));
    assert(!keyboard_actions_for_name(creature, "Storm"));
    assert(!keyboard_actions_for_name(creature, "Experience"));
    assert(keyboard_actions_for_name(creature, "Flying") == VOC_ABILITY);
    assert(!keyboard_actions_for_name(creature, "Stun"));
    assert(keyboard_actions_for_name(creature, "Prowess") == VOC_ABILITY);
    assert(!keyboard_actions_for_name(paper, "Poison"));
    assert(!keyboard_actions_for_name(paper, "+1/+1"));
    assert(!keyboard_actions_for_name(paper, "-2/-1"));
    assert(!keyboard_actions_for_name(creature, "-1/-1"));
    assert(!keyboard_actions_for_name(paper, "Treasure"));
    assert(!keyboard_actions_for_name(paper, "Blood"));
    assert(!keyboard_actions_for_name(paper, "Gold"));
    assert(keyboard_actions_for_name(keyboard_counters(), "Gold") == VOC_COUNTER);
    assert(keyboard_actions_for_name(names, "Gold") == VOC_QUANTITY);
    assert(!keyboard_actions_for_name(names, "Unlisted paper name"));
    assert(!keyboard_actions_for_name(paper, "Unlisted ability"));
    keyboard_t k = {.pool = names};
    assert(!keyboard_type(&k, ' '));
    assert(!keyboard_type(&k, '~') && !*k.typed);
    memset(k.typed, 'a', sizeof(k.typed) - 1);
    assert(!keyboard_type(&k, 'a'));
}

// Every eligible entry remains reachable, with its original punctuation and spaces.
static void check_catalog(keyboard_pool_t pool)
{
    size_t eligible = 0;
    for (size_t i = 0; i < pool.count; ++i) {
        const vocabulary_t *entry = &pool.entries[i];
        if (!pool.actions_for(entry)) continue;
        ++eligible;
        keyboard_t k = {.pool = pool};
        size_t length = 0;
        while (entry->name[length] && !k.preview) {
            assert(keyboard_type(&k, entry->name[length]));
            length = strlen(k.typed);
            assert(!strncasecmp(entry->name, k.typed, length));
        }
        if (k.preview) assert(k.preview == entry);
        else {
            matches_t m;
            keyboard_search(&k, &m);
            assert(m.total >= 1 && m.page[0] == entry);
        }
    }
    matches_t root;
    keyboard_search(&(keyboard_t){.pool = pool}, &root);
    assert(eligible == root.total);
}

// Search the complete result set, including a partial prefix shared by valid entries.
static void check_excluded(keyboard_pool_t pool, const char *prefix, const char *excluded)
{
    keyboard_t k = {.pool = pool};
    strcpy(k.typed, prefix);
    matches_t m;
    do {
        keyboard_search(&k, &m);
        for (size_t i = 0; i < MATCH_PAGE && m.page[i]; ++i)
            assert(strcmp(m.page[i]->name, excluded));
        k.offset += MATCH_PAGE;
    } while (k.offset < m.total);
}

static void check_ability_pool(bool creature)
{
    keyboard_pool_t pool = keyboard_abilities(creature);
    keyboard_pool_t counters = keyboard_counters();
    unsigned ability_role = creature ? VOC_CREATURE_ABILITY : VOC_ABILITY;
    for (size_t i = 0; i < vocabulary_count; ++i) {
        const vocabulary_t *entry = &vocabulary[i];
        assert(pool.actions_for(entry) == (entry->actions & ability_role ? VOC_ABILITY : 0));
        assert(counters.actions_for(entry) == (entry->actions & VOC_CREATURE_COUNTER ? VOC_COUNTER : 0));
    }
    const char *excluded[] = {"Acorn", "Acquired taste", "Arrow", "Art", "Poison"};
    for (size_t i = 0; i < sizeof(excluded) / sizeof(*excluded); ++i)
        assert(!keyboard_actions_for_name(counters, excluded[i]) && !keyboard_actions_for_name(pool, excluded[i]));
    assert(keyboard_actions_for_name(counters, "Stun") == VOC_COUNTER);
    assert(keyboard_actions_for_name(counters, "Shield") == VOC_COUNTER);
    assert(keyboard_actions_for_name(pool, "Echo") == VOC_ABILITY);
    assert(keyboard_actions_for_name(pool, "Flying") == VOC_ABILITY);
    assert(keyboard_actions_for_name(counters, "Flying") == VOC_COUNTER);
}

static void check_number_parameters(void)
{
    const unsigned number_flags = VOC_ABILITY_NUMBER | VOC_ABILITY_OPTIONAL_NUMBER;
    const struct { const char *name; unsigned flags; } cases[] = {
        {"Absorb", VOC_ABILITY_NUMBER}, {"Toxic", VOC_ABILITY_NUMBER}, {"Descend", VOC_ABILITY_NUMBER},
        {"Modular", VOC_ABILITY_NUMBER}, {"Crew", VOC_ABILITY_NUMBER},
        {"Vanishing", number_flags}, {"Suspend", number_flags},
        {"Sunburst", 0}, {"Ward", number_flags}, {"Station", 0}, {"Flying", 0}
    };
    keyboard_t picker = {.pool = keyboard_abilities(false)};
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        strcpy(picker.typed, cases[i].name);
        matches_t results;
        keyboard_search(&picker, &results);
        assert(results.total && !strcmp(results.page[0]->name, cases[i].name));
        assert((results.page[0]->actions & number_flags) == cases[i].flags);
        assert(!(picker.pool.actions_for(results.page[0]) & number_flags));
    }
}

int main(void)
{
    check_branches();
    check_completion_and_erase();
    check_actions();
    check_number_parameters();
    check_ability_pool(false);
    check_ability_pool(true);
    for (size_t i = 1; i < vocabulary_count; ++i)
        assert(strcasecmp(vocabulary[i-1].name, vocabulary[i].name) < 0);
    for (int creature = 0; creature <= 1; ++creature) {
        keyboard_pool_t pool = keyboard_abilities(creature);
        check_excluded(pool, "", "Treasure");
        check_excluded(pool, "Tr", "Treasure");
        keyboard_t k = {.pool = pool, .typed = "Treasur"};
        matches_t m;
        keyboard_search(&k, &m);
        assert(!m.next['e'] && !keyboard_type(&k, 'e'));
    }
    check_catalog(keyboard_names());
    check_catalog(keyboard_counters());
    check_catalog(keyboard_abilities(false));
    check_catalog(keyboard_abilities(true));
    printf("keyboard: verified all option pools over %zu catalog entries\n", vocabulary_count);
}
