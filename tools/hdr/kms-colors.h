/* SPDX-License-Identifier: GPL-2.0-only */
#ifndef H726_HDR_KMS_COLORS_H
#define H726_HDR_KMS_COLORS_H
#include <stdio.h>
struct h726_hdr_color_state {
        uint32_t encoding, range;
        uint64_t saved_encoding, saved_range, bt2020, limited;
        bool changed;
};

static int h726_hdr_read_colors(int fd, uint32_t plane, struct h726_hdr_color_state *s)
{
        drmModeObjectProperties *props=drmModeObjectGetProperties(fd,plane,DRM_MODE_OBJECT_PLANE);
        bool have_encoding=false,have_range=false;
        if (!props) return -1;
        for (unsigned int i=0;i<props->count_props;i++) {
                drmModePropertyRes *p=drmModeGetProperty(fd,props->props[i]);
                if (!p) continue;
                if (!strcmp(p->name,"COLOR_ENCODING")) {
                        s->encoding=p->prop_id;s->saved_encoding=props->prop_values[i];
                        for (int j=0;j<p->count_enums;j++)
                                if (strstr(p->enums[j].name,"BT.2020")) {
                                        s->bt2020=p->enums[j].value;have_encoding=true;
                                }
                }
                if (!strcmp(p->name,"COLOR_RANGE")) {
                        s->range=p->prop_id;s->saved_range=props->prop_values[i];
                        for (int j=0;j<p->count_enums;j++)
                                if (strstr(p->enums[j].name,"limited")) {
                                        s->limited=p->enums[j].value;have_range=true;
                                }
                }
                drmModeFreeProperty(p);
        }
        drmModeFreeObjectProperties(props);
        return have_encoding && have_range ? 0 : -1;
}

static int h726_hdr_set_colors(int fd, uint32_t plane, struct h726_hdr_color_state *s, bool restore, uint32_t flags)
{
        drmModeAtomicReq *req=drmModeAtomicAlloc();
        int ret;
        if (!req) return -1;
        if (drmModeAtomicAddProperty(req,plane,s->encoding,restore?s->saved_encoding:s->bt2020)<0 ||
            drmModeAtomicAddProperty(req,plane,s->range,restore?s->saved_range:s->limited)<0) {
                drmModeAtomicFree(req);return -1;
        }
        ret=drmModeAtomicCommit(fd,req,flags,NULL);
        drmModeAtomicFree(req);
        return ret;
}

static bool h726_hdr_reference_enabled(void)
{
        FILE *f=fopen("/sys/module/h726_afbd/parameters/hdr_reference","r");
        int c;
        if (!f) return false;
        c=fgetc(f);fclose(f);
        return c=='Y' || c=='1';
}

#endif
