// SPDX-License-Identifier: BSD-2-Clause-Patent
// The Apple80211 scan surface of WifiNet.cpp, as IO80211 26C5035r uses it. Host-tested by tests/wifi_scan_host.c.
// - The card capabilities (request 12): a bitmap, bit n in byte n / 8. Apple80211Scan keeps it at its context + 0x58 and tests two bits
//   before a scan: 22 (byte 2 bit 6), without which a scan that names networks fails at once with -3903 and never reaches the driver,
//   and 46 (byte 5 bit 6), with which the framework waits for the scan-done event (up to 20 s) before it reads the results.
//   airportd looks for a saved network it counts as hidden only by name, so without 22 such a network is never found and never joined.
// - The scan that names networks (request 86, 0x14e8 bytes, filled by __getScanData): 0x8 the number of SSID entries, 0xc the entries
//   (40 bytes each: version, length, 32 bytes), at most 9 names and one more, zeroed entry, the wildcard that asks every network to
//   answer; 0x19c/0x1a0 the BSSIDs; 0x200 the scan type (3: the results already held); 0x210/0x214 the channels.
#ifndef NT01_WIFI_SCAN_H
#define NT01_WIFI_SCAN_H
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define NT01_WIFI_CAPS_BYTES 12u
// TKIP, AES, AES-CCM, power management, short slot and preamble, WPA1, WPA2, WME, short guard interval at 20 MHz, scans that name
// networks, the end of a scan reported by the scan-done event, 802.11w MFP and WPA3-SAE (WEP bit 0 stays off).
#define NT01_WIFI_CAP_TKIP 1u
#define NT01_WIFI_CAP_WPA1 13u
#define NT01_WIFI_CAP_NAMED_SCAN 22u
#define NT01_WIFI_CAP_SCAN_DONE_EVENT 46u
#define NT01_WIFI_CAP_MFP_CAPABLE 48u
#define NT01_WIFI_CAP_MFP_REQUIRED 49u
#define NT01_WIFI_CAP_SAE 75u
#define NT01_WIFI_CAP_SAE_SHA256 76u

static inline void nt01_wifi_caps_fill(uint8_t caps[NT01_WIFI_CAPS_BYTES])
{
    static const uint8_t has[] = {
        NT01_WIFI_CAP_TKIP, 2, 3, 6, 9, 10, NT01_WIFI_CAP_WPA1, 14, 17, 19,
        NT01_WIFI_CAP_NAMED_SCAN, NT01_WIFI_CAP_SCAN_DONE_EVENT,
        NT01_WIFI_CAP_MFP_CAPABLE, NT01_WIFI_CAP_MFP_REQUIRED,
        NT01_WIFI_CAP_SAE, NT01_WIFI_CAP_SAE_SHA256,
    };
    memset(caps, 0, NT01_WIFI_CAPS_BYTES);
    for (size_t i = 0; i < sizeof has; ++i) caps[has[i] / 8] |= (uint8_t)(1u << (has[i] % 8));
}

#define NT01_WIFI_SCAN_MULTIPLE_BYTES 0x14e8u
#define NT01_WIFI_SCAN_SSID_COUNT 0x8u
#define NT01_WIFI_SCAN_SSIDS 0xcu
#define NT01_WIFI_SCAN_SSID_ENTRY 40u
#define NT01_WIFI_SCAN_SSID_MAX 10u   // 9 names and the wildcard
#define NT01_WIFI_SCAN_TYPE 0x200u
#define NT01_WIFI_SCAN_TYPE_CACHED 3u

struct nt01_wifi_scan_multiple {
    uint32_t named;      // entries with a name, in ssid[0..named)
    uint32_t wildcard;   // an entry without a name was given
    uint32_t scan_type;
    uint8_t length[NT01_WIFI_SCAN_SSID_MAX];
    uint8_t ssid[NT01_WIFI_SCAN_SSID_MAX][32];
};

static inline uint32_t nt01_wifi_scan_u32(const uint8_t *at) {uint32_t v; memcpy(&v, at, 4); return v;}

// 0 and *out filled, or -1 for a request shorter than its scan type, with more than NT01_WIFI_SCAN_SSID_MAX entries or a name longer
// than 32 bytes.
static inline int nt01_wifi_scan_multiple_parse(const uint8_t *req, size_t size, struct nt01_wifi_scan_multiple *out)
{
    memset(out, 0, sizeof *out);
    if (!req || size < NT01_WIFI_SCAN_TYPE + 4u) return -1;
    const uint32_t count = nt01_wifi_scan_u32(req + NT01_WIFI_SCAN_SSID_COUNT);
    if (count > NT01_WIFI_SCAN_SSID_MAX) return -1;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = req + NT01_WIFI_SCAN_SSIDS + i * NT01_WIFI_SCAN_SSID_ENTRY;
        const uint32_t length = nt01_wifi_scan_u32(entry + 4);
        if (length > 32) return -1;
        if (!length) {out->wildcard = 1; continue;}
        out->length[out->named] = (uint8_t)length;
        memcpy(out->ssid[out->named], entry + 8, length);
        ++out->named;
    }
    out->scan_type = nt01_wifi_scan_u32(req + NT01_WIFI_SCAN_TYPE);
    return 0;
}

// What the radio probes for (nw_wifi_scan takes one name or none): every network when the request has the wildcard or no name, the one
// name when it asks for exactly that one. Several names without the wildcard: every network too, which finds those that broadcast; a
// hidden one answers only a probe with its name, which takes probing for each name (not done).
static inline void nt01_wifi_scan_multiple_target(const struct nt01_wifi_scan_multiple *s, const uint8_t **ssid, uint32_t *length)
{
    if (s->named == 1 && !s->wildcard) {*ssid = s->ssid[0]; *length = s->length[0]; return;}
    *ssid = NULL;
    *length = 0;
}


// The channels a scan asks for (both requests, as __getScanData fills them): request 10 has their count at 0x44 and the list from
// 0x48, request 86 at 0x210 and from 0x214; 12 bytes each {version, channel, flags}, flags 0x8 2.4 GHz and 0x10 5 GHz (WifiNet.cpp
// fill_channel). They go to the radio as MHz (Ath12kWifi nw_wifi_scan_frequencies, at most 64): airportd's auto-join and dual-band
// scans name two to forty-two 2.4/5 GHz channels (often alongside 6 GHz entries in the raw request), and a scan of every band instead
// took about 15.7 s on WCN7850, past the 12 s it is waited for, so each one ended empty.
#define NT01_WIFI_SCAN_ONE_CHANNEL_COUNT 0x44u
#define NT01_WIFI_SCAN_ONE_CHANNELS 0x48u
#define NT01_WIFI_SCAN_MULTIPLE_CHANNEL_COUNT 0x210u
#define NT01_WIFI_SCAN_MULTIPLE_CHANNELS 0x214u
#define NT01_WIFI_SCAN_CHANNEL_ENTRY 12u
#define NT01_WIFI_SCAN_CHANNELS_READ 128u  // entries read (including filtered 6 GHz entries); a longer list is every band anyway
#define NT01_WIFI_SCAN_FREQUENCIES 64u     // Ath12kWifi NW_WIFI_SCAN_FREQUENCIES_MAX
#define NT01_WIFI_CHANNEL_2GHZ 0x8u
#define NT01_WIFI_CHANNEL_5GHZ 0x10u

// MHz of a channel this driver reports (2.4 and 5 GHz), 0 for another band.
static inline uint32_t nt01_wifi_channel_mhz(uint32_t channel, uint32_t flags)
{
    if (flags & NT01_WIFI_CHANNEL_2GHZ) return channel == 14 ? 2484 : channel >= 1 && channel <= 13 ? 2407 + 5 * channel : 0;
    if (flags & NT01_WIFI_CHANNEL_5GHZ) return channel >= 1 && channel <= 196 ? 5000 + 5 * channel : 0;
    return 0;
}

// The distinct frequencies asked for, in order, into mhz; 0 for every band: no list, none this driver reports, more entries than
// NT01_WIFI_SCAN_CHANNELS_READ or distinct frequencies than NT01_WIFI_SCAN_FREQUENCIES, or a list past the size copied.
static inline uint32_t nt01_wifi_scan_frequencies(const uint8_t *req, size_t size, uint32_t count_at, uint32_t list_at,
                                                   uint32_t mhz[NT01_WIFI_SCAN_FREQUENCIES])
{
    if (!req || size < (size_t)count_at + 4u) return 0;
    const uint32_t count = nt01_wifi_scan_u32(req + count_at);
    if (!count || count > NT01_WIFI_SCAN_CHANNELS_READ || size < (size_t)list_at + (size_t)count * NT01_WIFI_SCAN_CHANNEL_ENTRY) return 0;
    uint32_t n = 0;
    for (uint32_t i = 0; i < count; ++i) {
        const uint8_t *entry = req + list_at + i * NT01_WIFI_SCAN_CHANNEL_ENTRY;
        const uint32_t f = nt01_wifi_channel_mhz(nt01_wifi_scan_u32(entry + 4), nt01_wifi_scan_u32(entry + 8));
        if (!f) continue;
        uint32_t seen = 0;
        for (uint32_t k = 0; k < n; ++k) seen |= mhz[k] == f;
        if (seen) continue;
        if (n == NT01_WIFI_SCAN_FREQUENCIES) return 0;
        mhz[n++] = f;
    }
    return n;
}

#endif
