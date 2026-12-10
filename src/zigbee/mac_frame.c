#include "mac_diagnostics.h"
/* Raw nRF frame includes PHY length at byte zero. Inspect only unencrypted
   legacy-version MAC command headers; uncertain formats remain unclassified. */
bool gl_mac_is_data_request(const uint8_t *frame) {
    if (!frame || frame[0] < 5)
        return false;
    uint8_t low = frame[1], high = frame[2];
    if ((low & 7) != 3 || (low & 8) || (high & 1) || ((high >> 4) & 3) >= 2)
        return false;
    unsigned dst = (high >> 2) & 3, src = (high >> 6) & 3;
    /* Address mode 1 is reserved; 2/3 mean short/extended addresses. Derive the
     * command offset from both address fields and PAN-ID compression, rather
     * than assuming all parent polls use one fixed header size. */
    if (dst == 1 || src == 1)
        return false;
    unsigned offset = 4; /* PHY length, FCF, sequence number. */
    if (dst)
        offset += 2 + (dst == 2 ? 2 : 8);
    if (src)
        offset += ((low & 0x40) ? 0 : 2) + (src == 2 ? 2 : 8);
    /* Leave the two-byte FCS outside the readable command payload. MAC command
     * 0x04 is Data Request (parent poll), not an application data frame. */
    return offset <= (unsigned)frame[0] - 2 && frame[offset] == 4;
}
