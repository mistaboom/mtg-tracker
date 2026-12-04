#include "dice_entropy.h"
#include "bootloader_random.h"
#include "esp_random.h"
#ifdef ESP_PLATFORM
#include "esp_idf_version.h"
#if CONFIG_IDF_TARGET_ESP32S3 && ESP_IDF_VERSION_MAJOR == 5 && ESP_IDF_VERSION_MINOR == 5
#define RESTORE_S3_ADC_ENTROPY 1
#include "esp_private/sar_periph_ctrl.h"
#include "esp_private/regi2c_ctrl.h"
#endif
#endif

static bool in_tray;
static entropy_radio_t radio;
static bool sampling;

static void sample(bool needed)
{
    bool enable = needed && radio == RADIO_OFF;
    if (enable == sampling) return;
    if (enable) {
#ifdef RESTORE_S3_ADC_ENTROPY
        // IDF 5.5 leaves the S3 ADC in reset after the bootloader shuts it
        // down. Restore the sampler and its analog register access as in IDF 6.1.
        sar_periph_ctrl_adc_reset();
        regi2c_saradc_enable();
#endif
        bootloader_random_enable();
    } else {
        bootloader_random_disable();
#ifdef RESTORE_S3_ADC_ENTROPY
        regi2c_saradc_disable();
#endif
    }
    sampling = enable;
}

void dice_entropy_visit(bool visiting)
{
    in_tray = visiting;
    sample(in_tray);
}

void dice_entropy_radio(entropy_radio_t state)
{
    radio = state;
    sample(in_tray);
}

uint32_t dice_entropy_word(void)
{
    // A partially stopped driver can still own the ADC without supplying
    // RF entropy. The ordinary stuck-source check then offers Retry.
    return sampling || radio == RADIO_ON ? esp_random() : 0;
}

uint64_t dice_entropy_nonce(void)
{
    // Create can run outside Dice, before the radio supplies RNG entropy.
    sample(true);
    uint64_t value = dice_entropy_word();
    value = (value << 32) | dice_entropy_word();
    sample(in_tray);
    return value;
}
