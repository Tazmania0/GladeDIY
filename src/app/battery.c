#include "battery.h"
#include <zephyr/drivers/adc.h>
#include <zephyr/dt-bindings/adc/nrf-saadc.h>
#include <errno.h>
#include <hal/nrf_power.h>
bool gl_battery_usb_powered(void) {
    /* Passive VBUS status read: does not enable USB or its clocks. */
    return nrf_power_usbregstatus_vbusdet_get(NRF_POWER);
}
int gl_battery_read(uint16_t *millivolts) {
    /* Internal VDD input avoids an external divider/leakage path. This is MCU
     * rail voltage, not necessarily pack voltage on USB or a regulated supply. */
    if (!IS_ENABLED(CONFIG_GLADE_SUPPLY_VDD))
        return -ENOTSUP;
    const struct device *adc = DEVICE_DT_GET(DT_NODELABEL(adc));
    if (!device_is_ready(adc))
        return -ENODEV;
    struct adc_channel_cfg cfg = {.gain = ADC_GAIN_1_6,
                                  .reference = ADC_REF_INTERNAL,
                                  .acquisition_time = ADC_ACQ_TIME_DEFAULT,
                                  .channel_id = 0,
                                  .input_positive = NRF_SAADC_VDD};
    /* The internal reference makes the conversion independent of the measured
     * VDD itself. adc_read() can block, so callers must not hold a spinlock. */
    int rc = adc_channel_setup(adc, &cfg);
    int16_t raw = 0;
    struct adc_sequence sequence = {
        .channels = BIT(0), .buffer = &raw, .buffer_size = sizeof(raw), .resolution = 12};
    if (!rc)
        rc = adc_read(adc, &sequence);
    int32_t mv = raw;
    if (!rc)
        rc = adc_raw_to_millivolts(adc_ref_internal(adc), ADC_GAIN_1_6, 12, &mv);
    if (!rc && (mv < 0 || mv > UINT16_MAX))
        rc = -ERANGE;
    /* Leave the caller's output unchanged on error; it must explicitly decide
     * whether to retain a value, report unknown, or reject a motor start. */
    if (!rc)
        *millivolts = (uint16_t)mv;
    return rc;
}
