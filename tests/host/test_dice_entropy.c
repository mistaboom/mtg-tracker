#include <assert.h>
#include "bootloader_random.h"
#include "dice_entropy.h"
#include "esp_random.h"

bool host_entropy_active;
static bool wifi;

uint32_t esp_random(void)
{
    static uint32_t n;
    assert(host_entropy_active != wifi);
    return ++n;
}

int main(void)
{
    // Creating a group while standalone obtains entropy only for the nonce.
    assert(dice_entropy_nonce() == UINT64_C(0x100000002));
    assert(!host_entropy_active);
    dice_entropy_visit(true);
    dice_entropy_visit(true);
    assert(host_entropy_active);
    assert(dice_entropy_nonce() != 0);
    assert(host_entropy_active);

    // Wi-Fi startup or a retry can happen while the tray is already open.
    dice_entropy_radio(RADIO_TRANSITION);
    assert(!host_entropy_active);
    assert(dice_entropy_word() == 0 && dice_entropy_nonce() == 0);
    wifi = true;
    dice_entropy_radio(RADIO_ON);
    assert(dice_entropy_word() != 0);
    dice_entropy_visit(false);
    dice_entropy_visit(true);
    assert(dice_entropy_nonce() != 0);
    assert(!host_entropy_active);
    dice_entropy_radio(RADIO_TRANSITION);
    wifi = false;
    assert(dice_entropy_word() == 0 && !host_entropy_active);
    dice_entropy_radio(RADIO_OFF);
    assert(host_entropy_active);
    assert(dice_entropy_word() != 0);
    dice_entropy_visit(false);
    assert(!host_entropy_active);

    // Starting and stopping outside the tray leaves the sampler off.
    dice_entropy_radio(RADIO_TRANSITION);
    dice_entropy_radio(RADIO_OFF);
    assert(!host_entropy_active);
    return 0;
}
