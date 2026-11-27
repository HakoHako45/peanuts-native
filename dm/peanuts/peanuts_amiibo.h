#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    void     (*nfc_init)(void);
    void     (*nfc_fini)(void);
    int      (*nfc_state)(void);
    unsigned (*nfc_enabled)(void);

    void     (*nfp_init)(void);
    void     (*nfp_fini)(void);
    int      (*nfp_lib_state)(void);
    void     (*nfp_attach_avail)(void *ev);
    uint32_t (*nfp_list)(void *out_handles, int *n, int max);
    uint32_t (*nfp_npad_id)(uint32_t *out_id, const void *handle);
    uint32_t (*nfp_start)(const void *handle);
    uint32_t (*nfp_stop)(const void *handle);
    int      (*nfp_device_state)(const void *handle);
    uint32_t (*nfp_attach_act)(void *ev, const void *handle);
    uint32_t (*nfp_attach_deact)(void *ev, const void *handle);
    uint32_t (*nfp_mount)(const void *handle, int model, int target);
    uint32_t (*nfp_unmount)(const void *handle);
    uint32_t (*nfp_flush)(const void *handle);
    uint32_t (*nfp_restore)(const void *handle);
    uint32_t (*nfp_tag_info)(void *out, const void *handle);
    uint32_t (*nfp_model_info)(void *out, const void *handle);
    uint32_t (*nfp_common_info)(void *out, const void *handle);
    uint32_t (*nfp_reg_info)(void *out, const void *handle);
    uint32_t (*nfp_open_area)(const void *handle, uint32_t access_id);
    uint32_t (*nfp_get_area)(void *buf, uint64_t *out_sz, const void *handle, uint64_t cap);
    uint32_t (*nfp_set_area)(const void *handle, const void *buf, uint64_t sz);
    uint32_t (*nfp_nick_settings)(void *handle, uint8_t *changed, void *reg);
} dm_nfp_ops_t;

void dm_nfp_register(const dm_nfp_ops_t *ops);
void dm_time_set_live_offset(int64_t offset_sec);
int64_t dm_time_get_live_offset(void);

#ifdef __cplusplus
}
#endif
