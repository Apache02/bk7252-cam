#include <stdint.h>
#include <stddef.h>

// ---- 802.11r Mobility Domain suppression -------------------------------------
// wrapped: libip(me_mgmtframe.o), called from scanu.o via -Wl,--wrap
// The LMAC copies a BSS's Mobility Domain element into its mac_bss_info
// (MDID at +0x8c, FT capability/policy at +0x8e), and me_build_associate_req()
// then appends that MDE to the association request. Paired with our plain
// WPA2-PSK RSN IE, an AP advertising PSK + FT-PSK rejects that combination with
// status 43 (invalid AKMP). Since this port never does fast transition, always
// report "no MDE" so the association is a plain WPA2-PSK one.
void __wrap_me_extract_mobility_domain(const uint8_t *buffer, uint16_t buflen, uint8_t *bss) {
    (void)buffer;
    (void)buflen;
    bss[0x8c] = 0;
    bss[0x8d] = 0;
    bss[0x8e] = 0;
}
