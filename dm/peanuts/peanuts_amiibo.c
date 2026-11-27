// Peanuts Native: virtual Amiibo (NTAG215 AES-CTR + HMAC-SHA256, nn::nfp / nn::nfc backend) & live Switch clock offset.
#include "peanuts_amiibo.h"
#include "import/nx_crypto.h"
#include "../host/dm.h"
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

uint32_t hle_hid_connected_npad(void);
void hle_bind_system_event(void *ev, int autoclear);
void hle_clear_system_event(void *ev);
uint64_t hle_system_event_binding(void *ev);
int hle_signal_system_event_binding(uint64_t binding);

typedef uint32_t Result;
#define RES_OK 0u
#define NFP_RES(desc) (115u | ((uint32_t)(desc) << 9))
enum {
    NFP_ERR_DEVICE_NOT_FOUND = 64,
    NFP_ERR_INVALID_ARG      = 65,
    NFP_ERR_WRONG_AREA_SIZE  = 68,
    NFP_ERR_WRONG_STATE      = 73,
    NFP_ERR_TAG_REMOVED      = 97,
    NFP_ERR_NEED_REGISTER    = 120,
    NFP_ERR_NO_APP_AREA      = 128,
    NFP_ERR_CORRUPTED        = 144,
    NFP_ERR_WRONG_ACCESS_ID  = 152,
};

enum {
    NFP_DEV_INIT    = 0,
    NFP_DEV_SEARCH  = 1,
    NFP_DEV_FOUND   = 2,
    NFP_DEV_REMOVED = 3,
    NFP_DEV_MOUNTED = 4,
};

enum { NFP_MOUNT_ROM = 1, NFP_MOUNT_RAM = 2, NFP_MOUNT_ALL = 3 };
enum { AMIIBO_TAG_SIZE = 540, AMIIBO_INTL_SIZE = 520, AMIIBO_APP_AREA_SIZE = 0xD8 };

#define NFP_DEVICE_ID 0x4e465030u   // 'NFP0'
typedef struct { uint32_t id; uint8_t reserved[4]; } NfpDeviceHandle;

static void hmac_sha256(const uint8_t *key, size_t key_len, const uint8_t *msg, size_t msg_len, uint8_t out[32]) {
    uint8_t kpad[64], tk[32];
    if (key_len > 64) { nx_sha256(key, key_len, tk); key = tk; key_len = 32; }
    memset(kpad, 0, sizeof kpad);
    memcpy(kpad, key, key_len);
    for (size_t i = 0; i < 64; i++) kpad[i] ^= 0x36;
    NxSha256 s;
    nx_sha256_init(&s);
    nx_sha256_update(&s, kpad, 64);
    nx_sha256_update(&s, msg, msg_len);
    uint8_t inner[32];
    nx_sha256_final(&s, inner);

    memset(kpad, 0, sizeof kpad);
    memcpy(kpad, key, key_len);
    for (size_t i = 0; i < 64; i++) kpad[i] ^= 0x5c;
    nx_sha256_init(&s);
    nx_sha256_update(&s, kpad, 64);
    nx_sha256_update(&s, inner, 32);
    nx_sha256_final(&s, out);
}

typedef struct {
    uint8_t hmac_key[16];
    uint8_t type_string[14];
    uint8_t rfu;
    uint8_t magic_bytes_size;
    uint8_t magic_bytes[16];
    uint8_t xor_pad[32];
} amiibo_master_key_t;

typedef struct {
    amiibo_master_key_t data;
    amiibo_master_key_t tag;
} amiibo_keys_t;

typedef struct {
    uint8_t aes_key[16];
    uint8_t aes_iv[16];
    uint8_t hmac_key[16];
} amiibo_derived_t;

static void amiibo_derive_keys(const amiibo_master_key_t *mk, const uint8_t *intl, amiibo_derived_t *out) {
    uint8_t seed[64];
    memcpy(seed + 0x00, intl + 0x029, 0x02);
    memset(seed + 0x02, 0x00, 0x0E);
    memcpy(seed + 0x10, intl + 0x1D4, 0x08);
    memcpy(seed + 0x18, intl + 0x1D4, 0x08);
    memcpy(seed + 0x20, intl + 0x1E8, 0x20);

    uint8_t drbg_in[2 + 78];
    uint8_t *p = drbg_in + 2;
    memcpy(p, mk->type_string, 14); p += 14;
    size_t lead = 16 - mk->magic_bytes_size;
    memcpy(p, seed, lead); p += lead;
    memcpy(p, mk->magic_bytes, mk->magic_bytes_size); p += mk->magic_bytes_size;
    memcpy(p, seed + 16, 16); p += 16;
    for (int i = 0; i < 32; i++) p[i] = seed[32 + i] ^ mk->xor_pad[i];

    uint8_t block0[32], block1[32];
    drbg_in[0] = 0; drbg_in[1] = 0;
    hmac_sha256(mk->hmac_key, 16, drbg_in, sizeof drbg_in, block0);
    drbg_in[0] = 0; drbg_in[1] = 1;
    hmac_sha256(mk->hmac_key, 16, drbg_in, sizeof drbg_in, block1);

    memcpy(out->aes_key, block0, 16);
    memcpy(out->aes_iv, block0 + 16, 16);
    memcpy(out->hmac_key, block1, 16);
}

static void tag_to_internal(const uint8_t *tag, uint8_t *intl) {
    memcpy(intl + 0x000, tag + 0x008, 0x008);
    memcpy(intl + 0x008, tag + 0x080, 0x020);
    memcpy(intl + 0x028, tag + 0x010, 0x024);
    memcpy(intl + 0x04C, tag + 0x0A0, 0x168);
    memcpy(intl + 0x1B4, tag + 0x034, 0x020);
    memcpy(intl + 0x1D4, tag + 0x000, 0x008);
    memcpy(intl + 0x1DC, tag + 0x054, 0x02C);
}

static void internal_to_tag(const uint8_t *intl, uint8_t *tag) {
    memcpy(tag + 0x008, intl + 0x000, 0x008);
    memcpy(tag + 0x080, intl + 0x008, 0x020);
    memcpy(tag + 0x010, intl + 0x028, 0x024);
    memcpy(tag + 0x0A0, intl + 0x04C, 0x168);
    memcpy(tag + 0x034, intl + 0x1B4, 0x020);
    memcpy(tag + 0x000, intl + 0x1D4, 0x008);
    memcpy(tag + 0x054, intl + 0x1DC, 0x02C);
}

static void amiibo_cipher(const amiibo_derived_t *dk, const uint8_t *in, uint8_t *out) {
    NxAes aes;
    nx_aes_init(&aes, dk->aes_key);
    uint8_t ctr[16];
    memcpy(ctr, dk->aes_iv, 16);
    nx_aes_ctr(&aes, ctr, in + 0x02C, out + 0x02C, 0x188);
    memcpy(out + 0x000, in + 0x000, 0x008);
    memcpy(out + 0x028, in + 0x028, 0x004);
    memcpy(out + 0x1D4, in + 0x1D4, 0x034);
}

static int amiibo_unpack(const amiibo_keys_t *keys, const uint8_t *tag, uint8_t *plain) {
    uint8_t intl[AMIIBO_INTL_SIZE];
    amiibo_derived_t dk, tk;
    tag_to_internal(tag, intl);
    amiibo_derive_keys(&keys->data, intl, &dk);
    amiibo_derive_keys(&keys->tag, intl, &tk);
    amiibo_cipher(&dk, intl, plain);
    hmac_sha256(tk.hmac_key, 16, plain + 0x1D4, 0x034, plain + 0x1B4);
    hmac_sha256(dk.hmac_key, 16, plain + 0x029, 0x1DF, plain + 0x008);
    return memcmp(plain + 0x1B4, intl + 0x1B4, 32) == 0 && memcmp(plain + 0x008, intl + 0x008, 32) == 0;
}

static void amiibo_pack(const amiibo_keys_t *keys, const uint8_t *plain, uint8_t *tag) {
    uint8_t cipher[AMIIBO_INTL_SIZE];
    amiibo_derived_t dk, tk;
    amiibo_derive_keys(&keys->tag, plain, &tk);
    amiibo_derive_keys(&keys->data, plain, &dk);
    memset(cipher, 0, sizeof cipher);
    hmac_sha256(tk.hmac_key, 16, plain + 0x1D4, 0x034, cipher + 0x1B4);
    uint8_t msg[0x1DF];
    memcpy(msg, plain + 0x029, 0x18B);
    memcpy(msg + 0x18B, cipher + 0x1B4, 0x020);
    memcpy(msg + 0x1AB, plain + 0x1D4, 0x034);
    hmac_sha256(dk.hmac_key, 16, msg, sizeof msg, cipher + 0x008);
    amiibo_cipher(&dk, plain, cipher);
    internal_to_tag(cipher, tag);
}

static pthread_mutex_t g_mu = PTHREAD_MUTEX_INITIALIZER;
static int g_nfc_init, g_nfp_init;
static int g_dev_state = NFP_DEV_INIT;
static int g_mount_target, g_area_opened;

static int g_has_keys;
static amiibo_keys_t g_keys;

static int g_has_tag;
static int g_auto_remove = 1, g_tag_used;
static uint64_t g_tag_gen;
static uint8_t g_raw_tag[AMIIBO_TAG_SIZE];
static uint8_t g_plain[AMIIBO_INTL_SIZE];
static char g_tag_path[1024];
static int g_dirty;
static uint8_t g_dirty_tag[AMIIBO_TAG_SIZE];
static char g_dirty_path[1024];

static void *g_avail_ev, *g_act_ev, *g_deact_ev;
static uint64_t g_avail_bind, g_act_bind, g_deact_bind;

static uint16_t rd_be16(const uint8_t *p) { return (uint16_t)((p[0] << 8) | p[1]); }
static uint32_t rd_be32(const uint8_t *p) { return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3]; }
static void wr_be16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)(v >> 8); p[1] = (uint8_t)v; }
static void wr_be32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v; }
static void wr_le16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr_le32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void decode_amiibo_date(const uint8_t be[2], uint8_t out[4]) {
    uint16_t v = rd_be16(be);
    uint16_t year = (uint16_t)(2000 + ((v >> 9) & 0x7F));
    uint8_t month = (uint8_t)((v >> 5) & 0x0F);
    uint8_t day = (uint8_t)(v & 0x1F);
    if (month < 1 || month > 12 || day < 1 || day > 31) { year = 2000; month = 1; day = 1; }
    wr_le16(out + 0, year);
    out[2] = month;
    out[3] = day;
}

static void encode_now_amiibo_date(uint8_t out_be[2]) {
    time_t t = time(NULL) + dm_time_get_live_offset();
    struct tm tm;
    localtime_r(&t, &tm);
    int yr = (tm.tm_year + 1900) - 2000;
    if (yr < 0) yr = 0;
    if (yr > 127) yr = 127;
    uint16_t v = (uint16_t)(((yr & 0x7F) << 9) | (((tm.tm_mon + 1) & 0x0F) << 5) | (tm.tm_mday & 0x1F));
    wr_be16(out_be, v);
}

static void build_charinfo(uint8_t out[0x58], const uint8_t *uid8, const uint8_t *name_be10) {
    static const uint8_t k_def[0x58] = {
        0x10,0x20,0x30,0x40, 0x50,0x60,0x70,0x80, 0x90,0xA0,0xB0,0xC0, 0xD0,0xE0,0xF0,0x01,
        'A',0,'m',0,'i',0,'i',0,'b',0,'o',0,0,0,0,0, 0,0,0,0,0,0,0,
        4, 0, 64, 64, 0, 0, 0, 4, 0, 0, 68, 8, 0, 2, 8, 4, 3, 4, 2, 12, 6, 8, 4, 3, 6, 2, 10,
        1, 4, 9, 23, 19, 4, 3, 13, 8, 0, 4, 10, 0, 8, 4, 10, 0, 4, 2, 20, 0
    };
    memcpy(out, k_def, 0x58);
    memcpy(out, uid8, 8);
    if (name_be10) {
        for (int i = 0; i < 10; i++) {
            uint16_t ch = rd_be16(name_be10 + i * 2);
            wr_le16(out + 0x10 + i * 2, ch);
            if (!ch) break;
        }
    }
}

static int utf16be_to_utf8(const uint8_t *src, int max_chars, char *dst, int dst_cap) {
    int n = 0;
    for (int i = 0; i < max_chars; i++) {
        uint16_t c = rd_be16(src + i * 2);
        if (!c) break;
        if (c < 0x80) {
            if (n + 1 >= dst_cap) break;
            dst[n++] = (char)c;
        } else if (c < 0x800) {
            if (n + 2 >= dst_cap) break;
            dst[n++] = (char)(0xC0 | (c >> 6));
            dst[n++] = (char)(0x80 | (c & 0x3F));
        } else {
            if (n + 3 >= dst_cap) break;
            dst[n++] = (char)(0xE0 | (c >> 12));
            dst[n++] = (char)(0x80 | ((c >> 6) & 0x3F));
            dst[n++] = (char)(0x80 | (c & 0x3F));
        }
    }
    dst[n] = 0;
    return n;
}

static void *auto_remove_worker(void *arg) {
    uint64_t gen = (uint64_t)(uintptr_t)arg;
    usleep(300000);
    uint64_t deact_bind = 0;
    pthread_mutex_lock(&g_mu);
    if (g_auto_remove && g_has_tag && g_tag_used && g_tag_gen == gen && g_dev_state == NFP_DEV_FOUND) {
        g_has_tag = 0;
        g_tag_used = 0;
        g_mount_target = 0;
        g_area_opened = 0;
        g_dev_state = NFP_DEV_REMOVED;
        deact_bind = g_deact_bind;
        if (g_act_ev) hle_clear_system_event(g_act_ev);
        LOG("peanuts amiibo: auto-removed tag after scan");
    }
    pthread_mutex_unlock(&g_mu);
    if (deact_bind) hle_signal_system_event_binding(deact_bind);
    return NULL;
}

static int valid_handle(const void *h) { return h && ((const NfpDeviceHandle *)h)->id == NFP_DEVICE_ID; }

static void p_nfc_init(void) { pthread_mutex_lock(&g_mu); g_nfc_init = 1; pthread_mutex_unlock(&g_mu); }
static void p_nfc_fini(void) { pthread_mutex_lock(&g_mu); g_nfc_init = 0; pthread_mutex_unlock(&g_mu); }
static int p_nfc_state(void) { pthread_mutex_lock(&g_mu); int s = g_nfc_init; pthread_mutex_unlock(&g_mu); return s; }
static unsigned p_nfc_enabled(void) { return 1; }

static void p_nfp_init(void) {
    pthread_mutex_lock(&g_mu);
    g_nfp_init = 1;
    g_dev_state = NFP_DEV_INIT;
    g_mount_target = 0;
    g_area_opened = 0;
    pthread_mutex_unlock(&g_mu);
    LOG("peanuts amiibo: nn::nfp::Initialize (virtual NFC ready)");
}

static void p_nfp_fini(void) {
    pthread_mutex_lock(&g_mu);
    g_nfp_init = 0;
    g_dev_state = NFP_DEV_INIT;
    g_mount_target = 0;
    g_area_opened = 0;
    g_avail_ev = g_act_ev = g_deact_ev = NULL;
    g_avail_bind = g_act_bind = g_deact_bind = 0;
    pthread_mutex_unlock(&g_mu);
}

static int p_nfp_lib_state(void) {
    pthread_mutex_lock(&g_mu);
    int s = g_nfp_init;
    pthread_mutex_unlock(&g_mu);
    return s;
}

static void p_nfp_attach_avail(void *ev) {
    hle_bind_system_event(ev, 0);
    pthread_mutex_lock(&g_mu);
    g_avail_ev = ev;
    g_avail_bind = hle_system_event_binding(ev);
    pthread_mutex_unlock(&g_mu);
}

static Result p_nfp_list(void *out_handles, int *n, int max) {
    *n = 0;
    if (max >= 1 && out_handles) {
        NfpDeviceHandle *out = (NfpDeviceHandle *)out_handles;
        memset(&out[0], 0, sizeof out[0]);
        out[0].id = NFP_DEVICE_ID;
        *n = 1;
    }
    return RES_OK;
}

static Result p_nfp_npad_id(uint32_t *out_id, const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    *out_id = hle_hid_connected_npad();
    return RES_OK;
}

static Result p_nfp_start(const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    uint64_t act_bind = 0;
    pthread_mutex_lock(&g_mu);
    if (g_dev_state == NFP_DEV_INIT || g_dev_state == NFP_DEV_REMOVED) {
        if (g_has_tag) {
            g_dev_state = NFP_DEV_FOUND;
            act_bind = g_act_bind;
        } else {
            g_dev_state = NFP_DEV_SEARCH;
        }
    }
    pthread_mutex_unlock(&g_mu);
    if (act_bind) hle_signal_system_event_binding(act_bind);
    return RES_OK;
}

static Result p_nfp_stop(const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    pthread_mutex_lock(&g_mu);
    g_tag_gen++;
    if (g_auto_remove && g_tag_used) {
        g_has_tag = 0;
        g_tag_used = 0;
        LOG("peanuts amiibo: auto-removed tag on StopDetection");
    }
    g_dev_state = NFP_DEV_INIT;
    g_mount_target = 0;
    g_area_opened = 0;
    if (g_act_ev) hle_clear_system_event(g_act_ev);
    if (g_deact_ev) hle_clear_system_event(g_deact_ev);
    pthread_mutex_unlock(&g_mu);
    return RES_OK;
}

static int p_nfp_device_state(const void *h) {
    if (!valid_handle(h)) return 5;
    pthread_mutex_lock(&g_mu);
    int st = g_dev_state;
    pthread_mutex_unlock(&g_mu);
    return st;
}

static Result p_nfp_attach_act(void *ev, const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    hle_bind_system_event(ev, 0);
    uint64_t bind = hle_system_event_binding(ev);
    int sig = 0;
    pthread_mutex_lock(&g_mu);
    g_act_ev = ev;
    g_act_bind = bind;
    if (g_has_tag && g_dev_state == NFP_DEV_FOUND) sig = 1;
    pthread_mutex_unlock(&g_mu);
    if (sig && bind) hle_signal_system_event_binding(bind);
    return RES_OK;
}

static Result p_nfp_attach_deact(void *ev, const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    hle_bind_system_event(ev, 0);
    uint64_t bind = hle_system_event_binding(ev);
    pthread_mutex_lock(&g_mu);
    g_deact_ev = ev;
    g_deact_bind = bind;
    pthread_mutex_unlock(&g_mu);
    return RES_OK;
}

static Result p_nfp_mount(const void *h, int model, int target) {
    (void)model;
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag || g_dev_state == NFP_DEV_REMOVED || g_dev_state == NFP_DEV_SEARCH || g_dev_state == NFP_DEV_INIT) {
        r = NFP_RES(NFP_ERR_TAG_REMOVED);
    } else if (g_dev_state != NFP_DEV_FOUND) {
        r = NFP_RES(NFP_ERR_WRONG_STATE);
    } else {
        g_mount_target = target ? target : NFP_MOUNT_ALL;
        g_dev_state = NFP_DEV_MOUNTED;
        g_area_opened = 0;
        g_tag_used = 1;
        g_tag_gen++;
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_unmount(const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    uint64_t schedule_gen = 0;
    if (g_dev_state == NFP_DEV_MOUNTED) {
        g_dev_state = g_has_tag ? NFP_DEV_FOUND : NFP_DEV_REMOVED;
        g_mount_target = 0;
        g_area_opened = 0;
        if (g_auto_remove && g_has_tag && g_tag_used) schedule_gen = ++g_tag_gen;
    } else if (!g_has_tag) {
        r = NFP_RES(NFP_ERR_TAG_REMOVED);
    } else {
        r = NFP_RES(NFP_ERR_WRONG_STATE);
    }
    pthread_mutex_unlock(&g_mu);
    if (schedule_gen) {
        pthread_t th;
        pthread_attr_t attr;
        pthread_attr_init(&attr);
        pthread_attr_setdetachstate(&attr, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&th, &attr, auto_remove_worker, (void *)(uintptr_t)schedule_gen) != 0) {
            LOG("peanuts amiibo: failed to spawn auto-remove worker");
        }
        pthread_attr_destroy(&attr);
    }
    return r;
}

static Result p_nfp_flush(const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag) r = NFP_RES(NFP_ERR_TAG_REMOVED);
    else if (g_dev_state != NFP_DEV_MOUNTED || !(g_mount_target & NFP_MOUNT_RAM)) r = NFP_RES(NFP_ERR_WRONG_STATE);
    else if (!g_has_keys) r = NFP_RES(NFP_ERR_CORRUPTED);
    else {
        uint16_t wc = rd_be16(g_plain + 0x29);
        if (wc < 0xFFFF) wc++;
        wr_be16(g_plain + 0x29, wc);
        uint16_t swc = rd_be16(g_plain + 0x2C + 0x88);
        if (swc < 0xFFFF) swc++;
        wr_be16(g_plain + 0x2C + 0x88, swc);
        encode_now_amiibo_date(g_plain + 0x2C + 0x06);
        amiibo_pack(&g_keys, g_plain, g_raw_tag);
        memcpy(g_dirty_tag, g_raw_tag, AMIIBO_TAG_SIZE);
        snprintf(g_dirty_path, sizeof g_dirty_path, "%s", g_tag_path);
        g_dirty = 1;
        LOG("peanuts amiibo: flushed updated tag (write count %u)", (unsigned)wc);
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_restore(const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag) r = NFP_RES(NFP_ERR_TAG_REMOVED);
    else if (!g_has_keys || !amiibo_unpack(&g_keys, g_raw_tag, g_plain)) r = NFP_RES(NFP_ERR_CORRUPTED);
    else g_area_opened = 0;
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_tag_info(void *out, const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    if (!out) return NFP_RES(NFP_ERR_INVALID_ARG);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag || (g_dev_state != NFP_DEV_FOUND && g_dev_state != NFP_DEV_MOUNTED)) {
        r = NFP_RES(NFP_ERR_TAG_REMOVED);
    } else {
        uint8_t *t = (uint8_t *)out;
        memset(t, 0, 0x58);
        t[0] = g_raw_tag[0]; t[1] = g_raw_tag[1]; t[2] = g_raw_tag[2];
        t[3] = g_raw_tag[4]; t[4] = g_raw_tag[5]; t[5] = g_raw_tag[6]; t[6] = g_raw_tag[7];
        t[0x0A] = 7;
        wr_le32(t + 0x20, 1);
        wr_le32(t + 0x24, 2);
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_model_info(void *out, const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    if (!out) return NFP_RES(NFP_ERR_INVALID_ARG);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag) r = NFP_RES(NFP_ERR_TAG_REMOVED);
    else if (g_dev_state != NFP_DEV_MOUNTED || !(g_mount_target & NFP_MOUNT_ROM)) r = NFP_RES(NFP_ERR_WRONG_STATE);
    else {
        const uint8_t *id = g_plain + 0x1DC;
        uint8_t *m = (uint8_t *)out;
        memset(m, 0, 0x40);
        m[0] = id[0]; m[1] = id[1]; m[2] = id[2];
        m[3] = id[3];
        m[4] = id[5]; m[5] = id[4];
        m[6] = id[6];
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_common_info(void *out, const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    if (!out) return NFP_RES(NFP_ERR_INVALID_ARG);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag) r = NFP_RES(NFP_ERR_TAG_REMOVED);
    else if (g_dev_state != NFP_DEV_MOUNTED || !(g_mount_target & NFP_MOUNT_RAM)) r = NFP_RES(NFP_ERR_WRONG_STATE);
    else {
        uint8_t *c = (uint8_t *)out;
        memset(c, 0, 0x40);
        decode_amiibo_date(g_plain + 0x2C + 0x06, c + 0x00);
        wr_le16(c + 0x04, rd_be16(g_plain + 0x29));
        c[0x06] = g_plain[0x2B];
        wr_le32(c + 0x08, AMIIBO_APP_AREA_SIZE);
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_reg_info(void *out, const void *h) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    if (!out) return NFP_RES(NFP_ERR_INVALID_ARG);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag) r = NFP_RES(NFP_ERR_TAG_REMOVED);
    else if (g_dev_state != NFP_DEV_MOUNTED || !(g_mount_target & NFP_MOUNT_RAM)) r = NFP_RES(NFP_ERR_WRONG_STATE);
    else if (!(g_plain[0x2C] & 0x10)) {
        r = NFP_RES(NFP_ERR_NEED_REGISTER);
    } else {
        uint8_t *reg = (uint8_t *)out;
        memset(reg, 0, 0x100);
        build_charinfo(reg + 0x00, g_plain + 0x1D4, g_plain + 0x2C + 0x0C);
        decode_amiibo_date(g_plain + 0x2C + 0x04, reg + 0x58);
        utf16be_to_utf8(g_plain + 0x2C + 0x0C, 10, (char *)(reg + 0x5C), 0x29);
        reg[0x85] = g_plain[0x2C] & 0x0F;
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_open_area(const void *h, uint32_t access_id) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag) r = NFP_RES(NFP_ERR_TAG_REMOVED);
    else if (g_dev_state != NFP_DEV_MOUNTED || !(g_mount_target & NFP_MOUNT_RAM)) r = NFP_RES(NFP_ERR_WRONG_STATE);
    else if (!(g_plain[0x2C] & 0x20)) r = NFP_RES(NFP_ERR_NO_APP_AREA);
    else if (rd_be32(g_plain + 0x2C + 0x8A) != access_id) r = NFP_RES(NFP_ERR_WRONG_ACCESS_ID);
    else g_area_opened = 1;
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_get_area(void *buf, uint64_t *out_sz, const void *h, uint64_t cap) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    if (!buf || !out_sz) return NFP_RES(NFP_ERR_INVALID_ARG);
    if (cap < AMIIBO_APP_AREA_SIZE) return NFP_RES(NFP_ERR_WRONG_AREA_SIZE);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag) r = NFP_RES(NFP_ERR_TAG_REMOVED);
    else if (g_dev_state != NFP_DEV_MOUNTED || !(g_mount_target & NFP_MOUNT_RAM) || !g_area_opened) r = NFP_RES(NFP_ERR_WRONG_STATE);
    else if (!(g_plain[0x2C] & 0x20)) r = NFP_RES(NFP_ERR_NO_APP_AREA);
    else {
        memcpy(buf, g_plain + 0xDC, AMIIBO_APP_AREA_SIZE);
        *out_sz = AMIIBO_APP_AREA_SIZE;
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_set_area(const void *h, const void *buf, uint64_t sz) {
    if (!valid_handle(h)) return NFP_RES(NFP_ERR_DEVICE_NOT_FOUND);
    if (!buf || sz > AMIIBO_APP_AREA_SIZE) return NFP_RES(NFP_ERR_WRONG_AREA_SIZE);
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag) r = NFP_RES(NFP_ERR_TAG_REMOVED);
    else if (g_dev_state != NFP_DEV_MOUNTED || !(g_mount_target & NFP_MOUNT_RAM) || !g_area_opened) r = NFP_RES(NFP_ERR_WRONG_STATE);
    else if (!(g_plain[0x2C] & 0x20)) r = NFP_RES(NFP_ERR_NO_APP_AREA);
    else {
        memset(g_plain + 0xDC, 0, AMIIBO_APP_AREA_SIZE);
        memcpy(g_plain + 0xDC, buf, (size_t)sz);
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static Result p_nfp_nick_settings(void *h, uint8_t *changed, void *reg_out) {
    if (h) {
        memset(h, 0, sizeof(NfpDeviceHandle));
        ((NfpDeviceHandle *)h)->id = NFP_DEVICE_ID;
    }
    pthread_mutex_lock(&g_mu);
    Result r = RES_OK;
    if (!g_has_tag || !g_has_keys) {
        if (changed) *changed = 0;
        r = NFP_RES(NFP_ERR_TAG_REMOVED);
    } else {
        g_plain[0x2C] |= 0x10;
        const char *def = "Amiibo";
        memset(g_plain + 0x2C + 0x0C, 0, 20);
        for (int i = 0; def[i]; i++) wr_be16(g_plain + 0x2C + 0x0C + i * 2, (uint8_t)def[i]);
        encode_now_amiibo_date(g_plain + 0x2C + 0x04);
        encode_now_amiibo_date(g_plain + 0x2C + 0x06);
        amiibo_pack(&g_keys, g_plain, g_raw_tag);
        memcpy(g_dirty_tag, g_raw_tag, AMIIBO_TAG_SIZE);
        snprintf(g_dirty_path, sizeof g_dirty_path, "%s", g_tag_path);
        g_dirty = 1;
        if (reg_out) {
            uint8_t *reg = (uint8_t *)reg_out;
            memset(reg, 0, 0x100);
            build_charinfo(reg + 0x00, g_plain + 0x1D4, g_plain + 0x2C + 0x0C);
            decode_amiibo_date(g_plain + 0x2C + 0x04, reg + 0x58);
            utf16be_to_utf8(g_plain + 0x2C + 0x0C, 10, (char *)(reg + 0x5C), 0x29);
            reg[0x85] = g_plain[0x2C] & 0x0F;
        }
        if (changed) *changed = 1;
    }
    pthread_mutex_unlock(&g_mu);
    return r;
}

static const dm_nfp_ops_t g_ops = {
    .nfc_init = p_nfc_init, .nfc_fini = p_nfc_fini, .nfc_state = p_nfc_state, .nfc_enabled = p_nfc_enabled,
    .nfp_init = p_nfp_init, .nfp_fini = p_nfp_fini, .nfp_lib_state = p_nfp_lib_state,
    .nfp_attach_avail = p_nfp_attach_avail, .nfp_list = p_nfp_list, .nfp_npad_id = p_nfp_npad_id,
    .nfp_start = p_nfp_start, .nfp_stop = p_nfp_stop, .nfp_device_state = p_nfp_device_state,
    .nfp_attach_act = p_nfp_attach_act, .nfp_attach_deact = p_nfp_attach_deact,
    .nfp_mount = p_nfp_mount, .nfp_unmount = p_nfp_unmount, .nfp_flush = p_nfp_flush, .nfp_restore = p_nfp_restore,
    .nfp_tag_info = p_nfp_tag_info, .nfp_model_info = p_nfp_model_info,
    .nfp_common_info = p_nfp_common_info, .nfp_reg_info = p_nfp_reg_info,
    .nfp_open_area = p_nfp_open_area, .nfp_get_area = p_nfp_get_area, .nfp_set_area = p_nfp_set_area,
    .nfp_nick_settings = p_nfp_nick_settings,
};

__attribute__((constructor))
static void peanuts_amiibo_ctor(void) { dm_nfp_register(&g_ops); }

__attribute__((visibility("default")))
void nxhost_peanuts_time_offset_set(int64_t offset_sec) { dm_time_set_live_offset(offset_sec); }

__attribute__((visibility("default")))
int64_t nxhost_peanuts_time_offset_get(void) { return dm_time_get_live_offset(); }

__attribute__((visibility("default")))
int nxhost_peanuts_amiibo_set_keys(const uint8_t *keys, int len) {
    if (!keys || len != 160) return 0;
    amiibo_keys_t k;
    memcpy(&k, keys, 160);
    if (k.data.magic_bytes_size > 16 || k.tag.magic_bytes_size > 16) return 0;
    pthread_mutex_lock(&g_mu);
    g_keys = k;
    g_has_keys = 1;
    pthread_mutex_unlock(&g_mu);
    LOG("peanuts amiibo: loaded key_retail.bin");
    return 1;
}

__attribute__((visibility("default")))
int nxhost_peanuts_amiibo_place(const uint8_t *bin, int len, const char *path) {
    if (!bin || len < 532) return -1;
    uint8_t raw[AMIIBO_TAG_SIZE];
    memset(raw, 0, sizeof raw);
    memcpy(raw, bin, len > AMIIBO_TAG_SIZE ? AMIIBO_TAG_SIZE : len);

    pthread_mutex_lock(&g_mu);
    if (!g_has_keys) {
        pthread_mutex_unlock(&g_mu);
        LOG("[RED] peanuts amiibo: place failed (key_retail.bin not loaded)");
        return -2;
    }
    uint8_t plain[AMIIBO_INTL_SIZE];
    if (!amiibo_unpack(&g_keys, raw, plain)) {
        pthread_mutex_unlock(&g_mu);
        LOG("[RED] peanuts amiibo: HMAC check failed (invalid .bin or wrong key_retail.bin)");
        return -3;
    }
    int was_active = (g_dev_state == NFP_DEV_MOUNTED || g_dev_state == NFP_DEV_FOUND);
    uint64_t deact_bind = was_active ? g_deact_bind : 0;
    uint64_t act_bind = 0;

    memcpy(g_raw_tag, raw, AMIIBO_TAG_SIZE);
    memcpy(g_plain, plain, AMIIBO_INTL_SIZE);
    snprintf(g_tag_path, sizeof g_tag_path, "%s", path ? path : "");
    g_has_tag = 1;
    g_tag_used = 0;
    g_tag_gen++;
    g_mount_target = 0;
    g_area_opened = 0;
    if (g_dev_state == NFP_DEV_SEARCH || g_dev_state == NFP_DEV_REMOVED || was_active) {
        g_dev_state = NFP_DEV_FOUND;
        act_bind = g_act_bind;
    }
    int st_after = g_dev_state;
    pthread_mutex_unlock(&g_mu);

    if (deact_bind) hle_signal_system_event_binding(deact_bind);
    if (act_bind) hle_signal_system_event_binding(act_bind);
    LOG("peanuts amiibo: placed %02x%02x%02x%02x-%02x%02x%02x%02x (state=%d)",
        plain[0x1DC], plain[0x1DD], plain[0x1DE], plain[0x1DF],
        plain[0x1E0], plain[0x1E1], plain[0x1E2], plain[0x1E3], st_after);
    return 0;
}

__attribute__((visibility("default")))
void nxhost_peanuts_amiibo_remove(void) {
    uint64_t deact_bind = 0;
    pthread_mutex_lock(&g_mu);
    int had = g_has_tag;
    g_has_tag = 0;
    g_tag_used = 0;
    g_tag_gen++;
    g_mount_target = 0;
    g_area_opened = 0;
    if (had && (g_dev_state == NFP_DEV_FOUND || g_dev_state == NFP_DEV_MOUNTED)) {
        g_dev_state = NFP_DEV_REMOVED;
        deact_bind = g_deact_bind;
    } else if (g_dev_state == NFP_DEV_REMOVED) {
        g_dev_state = NFP_DEV_SEARCH;
    }
    if (g_act_ev) hle_clear_system_event(g_act_ev);
    pthread_mutex_unlock(&g_mu);
    if (deact_bind) hle_signal_system_event_binding(deact_bind);
    LOG("peanuts amiibo: removed tag");
}

__attribute__((visibility("default")))
void nxhost_peanuts_amiibo_set_auto_remove(int enabled) {
    pthread_mutex_lock(&g_mu);
    g_auto_remove = enabled ? 1 : 0;
    pthread_mutex_unlock(&g_mu);
}

__attribute__((visibility("default")))
int nxhost_peanuts_amiibo_status(char *out, int out_cap) {
    if (!out || out_cap <= 0) return 0;
    pthread_mutex_lock(&g_mu);
    const char *st = g_dev_state == NFP_DEV_INIT ? "idle"
                   : g_dev_state == NFP_DEV_SEARCH ? "searching"
                   : g_dev_state == NFP_DEV_FOUND ? "found"
                   : g_dev_state == NFP_DEV_REMOVED ? "removed"
                   : g_dev_state == NFP_DEV_MOUNTED ? "mounted" : "unknown";
    int n = snprintf(out, (size_t)out_cap, "keys=%d\nnfp=%d\nstate=%s\nhas_tag=%d\ndirty=%d\npath=%s\n",
                     g_has_keys, g_nfp_init, st, g_has_tag, g_dirty, g_tag_path);
    pthread_mutex_unlock(&g_mu);
    return n;
}

__attribute__((visibility("default")))
int nxhost_peanuts_amiibo_take_dirty(uint8_t *out540, int cap, char *path_out, int path_cap) {
    if (!out540 || cap < AMIIBO_TAG_SIZE) return 0;
    pthread_mutex_lock(&g_mu);
    if (!g_dirty) { pthread_mutex_unlock(&g_mu); return 0; }
    memcpy(out540, g_dirty_tag, AMIIBO_TAG_SIZE);
    if (path_out && path_cap > 0) snprintf(path_out, (size_t)path_cap, "%s", g_dirty_path);
    g_dirty = 0;
    pthread_mutex_unlock(&g_mu);
    return AMIIBO_TAG_SIZE;
}
