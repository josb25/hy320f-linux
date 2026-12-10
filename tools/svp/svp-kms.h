/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef H726_SVP_KMS_H
#define H726_SVP_KMS_H
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <xf86drm.h>
#include <xf86drmMode.h>
#include <drm_fourcc.h>

#define W 1920
#define H 1080
#define HP 1088
#define NPROPS 10

static const char *const names[NPROPS] = {
        "FB_ID", "CRTC_ID", "SRC_X", "SRC_Y", "SRC_W", "SRC_H",
        "CRTC_X", "CRTC_Y", "CRTC_W", "CRTC_H",
};
struct plane {
        uint32_t id, prop[NPROPS];
        uint64_t saved[NPROPS];
};
static inline int read_plane(int fd, uint32_t id, struct plane *p, uint64_t *type)
{
        drmModeObjectProperties *props;
        unsigned int i, j, found = 0;

        p->id = id;
        *type = UINT64_MAX;
        props = drmModeObjectGetProperties(fd, id, DRM_MODE_OBJECT_PLANE);
        if (!props)
                return -1;
        for (i = 0; i < props->count_props; i++) {
                drmModePropertyRes *prop = drmModeGetProperty(fd, props->props[i]);
                if (!prop)
                        continue;
                if (!strcmp(prop->name, "type"))
                        *type = props->prop_values[i];
                for (j = 0; j < NPROPS; j++) {
                        if (strcmp(prop->name, names[j]))
                                continue;
                        p->prop[j] = prop->prop_id;
                        p->saved[j] = props->prop_values[i];
                        found++;
                }
                drmModeFreeProperty(prop);
        }
        drmModeFreeObjectProperties(props);
        return found == NPROPS ? 0 : -1;
}

static inline int add_plane(drmModeAtomicReq *req, const struct plane *p,
                     const uint64_t *values)
{
        unsigned int i;

        for (i = 0; i < NPROPS; i++)
                if (drmModeAtomicAddProperty(req, p->id, p->prop[i], values[i]) < 0)
                        return -1;
        return 0;
}

/* kind 0 = valid; 1 = unsupported scaling; 2 = untested UI/video blending. */
static inline int commit(int fd, const struct plane *primary, const struct plane *video,
                  uint32_t crtc, uint32_t fb, bool restore, uint32_t flags, int kind)
{
        uint64_t pv[NPROPS], vv[NPROPS] = {
                fb, crtc, 0, 0, W << 16, H << 16, 0, 0, W, H,
        };
        drmModeAtomicReq *req = drmModeAtomicAlloc();
        int ret;

        if (!req)
                return -ENOMEM;
        memcpy(pv, primary->saved, sizeof(pv));
        if (restore) {
                memcpy(vv, video->saved, sizeof(vv));
        } else {
                if (kind != 2) {
                        pv[0] = 0;
                        pv[1] = 0;
                }
                if (kind == 1)
                        vv[4] = 1280 << 16;
        }
        if (add_plane(req, primary, pv) || add_plane(req, video, vv)) {
                drmModeAtomicFree(req);
                return -EINVAL;
        }
        ret = drmModeAtomicCommit(fd, req, flags, NULL);
        if (ret)
                ret = -errno;
        drmModeAtomicFree(req);
        return ret;
}

#endif
