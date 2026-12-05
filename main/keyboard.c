#include "keyboard.h"
#include <string.h>
#include <strings.h>

const vocabulary_t vocabulary[] = {
#include "vocabulary.inc"
};
const size_t vocabulary_count = sizeof(vocabulary) / sizeof(*vocabulary);

static unsigned name_actions(const vocabulary_t *entry)
{
    return entry->actions & (VOC_CREATURE | VOC_QUANTITY);
}

static unsigned paper_ability(const vocabulary_t *entry)
{
    return entry->actions & VOC_ABILITY;
}

static unsigned creature_ability(const vocabulary_t *entry)
{
    return entry->actions & VOC_CREATURE_ABILITY ? VOC_ABILITY : 0;
}

static unsigned creature_counter(const vocabulary_t *entry)
{
    return entry->actions & VOC_CREATURE_COUNTER ? VOC_COUNTER : 0;
}

keyboard_pool_t keyboard_names(void)
{
    return (keyboard_pool_t){vocabulary, vocabulary_count, name_actions};
}

keyboard_pool_t keyboard_abilities(bool creature)
{
    return (keyboard_pool_t){vocabulary, vocabulary_count, creature ? creature_ability : paper_ability};
}

keyboard_pool_t keyboard_counters(void)
{
    return (keyboard_pool_t){vocabulary, vocabulary_count, creature_counter};
}

static char lower(char c) { return c >= 'A' && c <= 'Z' ? c + 'a' - 'A' : c; }

// The generated catalog is case-insensitively sorted. Other option pools
// retain their supplied order for suggestions and pagination.
static size_t first_candidate(keyboard_pool_t pool, const char *prefix)
{
    if (!*prefix || pool.entries != vocabulary) return 0;
    size_t first = 0, end = pool.count;
    while (first < end) {
        size_t mid = first + (end - first) / 2;
        if (strcasecmp(pool.entries[mid].name, prefix) < 0) first = mid + 1;
        else end = mid;
    }
    return first;
}

void keyboard_search(const keyboard_t *k, matches_t *m)
{
    *m = (matches_t){0};
    size_t length = strlen(k->typed);
    const char *first_match = NULL;
    for (size_t i = first_candidate(k->pool, k->typed); i < k->pool.count; ++i) {
        const vocabulary_t *entry = &k->pool.entries[i];
        const char *name = entry->name;
        if (length && strncasecmp(name, k->typed, length) != 0) {
            if (k->pool.entries == vocabulary) break;
            continue;
        }
        if (!k->pool.actions_for(entry)) continue;
        if (!first_match) {
            first_match = name;
            m->common_length = strlen(name);
        } else if (m->common_length > length) {
            size_t j = length;
            while (j < m->common_length && lower(name[j]) == lower(first_match[j])) ++j;
            m->common_length = j;
        }
        unsigned char next = (unsigned char)lower(name[length]);
        if (next && next < sizeof(m->next)) m->next[next] = true;
        if (m->total >= k->offset && m->total - k->offset < MATCH_PAGE)
            m->page[m->total - k->offset] = entry;
        ++m->total;
    }
}

bool keyboard_type(keyboard_t *k, char key)
{
    size_t n = strlen(k->typed);
    if (k->preview || n + 1 >= sizeof(k->typed) || key < 32 || key > 126) return false;
    if (key == ' ' && (!n || k->typed[n-1] == ' ')) return false;
    if (n && k->typed[n-1] != ' ') key = lower(key);
    k->typed[n] = key;
    k->typed[n+1] = 0;
    size_t previous_offset = k->offset;
    k->offset = 0;
    matches_t matches;
    keyboard_search(k, &matches);
    if (!matches.total) {
        k->typed[n] = 0;
        k->offset = previous_offset;
        return false;
    }
    k->auto_filled[n] = false;
    if (matches.total == 1) {
        k->preview = matches.page[0];
    } else {
        size_t end = n + 1;
        while (end < matches.common_length && end + 1 < sizeof(k->typed)) {
            k->typed[end] = matches.page[0]->name[end];
            k->auto_filled[end] = true;
            ++end;
        }
        k->typed[end] = 0;
    }
    return true;
}

void keyboard_back(keyboard_t *k)
{
    size_t n = strlen(k->typed);
    if (n) {
        --n;
        if (k->auto_filled[n]) {
            while (n && k->auto_filled[n - 1]) --n;
        }
        k->typed[n] = 0;
    }
    k->preview = NULL;
    k->offset = 0;
}

unsigned keyboard_actions_for_name(keyboard_pool_t pool, const char *name)
{
    for (size_t i = first_candidate(pool, name); i < pool.count; ++i) {
        const vocabulary_t *entry = &pool.entries[i];
        if (strcasecmp(entry->name, name) == 0) return pool.actions_for(entry);
        if (pool.entries == vocabulary) break;
    }
    return 0;
}
