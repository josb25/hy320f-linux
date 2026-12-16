// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal KMS driver for the Allwinner H726 TV display path (HY320F).
 *
 * Phase 1: the boot loader (stock U-Boot fastlogo) has already powered the
 * panel and configured the whole pipeline (AFBD -> SVP -> KSC -> LVDS). This
 * driver takes it over: one CRTC with one full-screen primary plane, scanned
 * out linearly by the AFBD block. A page flip is a write of the AFBD source
 * address (0x178) followed by the 0x144 latch; without the latch the old
 * buffer stays on screen (2026-11-10).
 *
 * Vblank: SPI 112 ("osd-afbd" in the vendor DT) is a level interrupt driven
 * by AFBD 0x168 bit1, a frame event at 60.15 Hz, write-1-to-clear. A latch
 * written at any point of a frame lands 0.15 ms after the next frame event
 * (tools/vbprobe.c), so that event is the flip-done signal. Without an
 * interrupt in the DT the driver falls back to the DRM vblank timer.
 *
 * The timing generator lives in the LVDS "buf" bank: 0x20 = vtotal << 16 |
 * htotal, 0x24 = vactive << 16 | hactive, 0x00 bits 27:16 = current line.
 */

#include <linux/aperture.h>
#include <linux/capability.h>
#include <linux/mutex.h>
#include <linux/slab.h>
#include <linux/dma-mapping.h>
#include <linux/delay.h>
#include <linux/sizes.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/iopoll.h>
#include <linux/jiffies.h>
#include <linux/ktime.h>
#include <linux/seq_file.h>
#include <linux/module.h>
#include <linux/of.h>
#include <linux/platform_device.h>

#include <drm/clients/drm_client_setup.h>
#include <drm/drm_atomic.h>
#include <drm/drm_atomic_helper.h>
#include <drm/drm_crtc_helper.h>
#include <drm/drm_color_mgmt.h>
#include <drm/drm_drv.h>
#include <drm/drm_debugfs.h>
#include <drm/drm_edid.h>
#include <drm/drm_fb_dma_helper.h>
#include <drm/drm_fbdev_dma.h>
#include <drm/drm_fourcc.h>
#include <drm/drm_framebuffer.h>
#include <drm/drm_gem_dma_helper.h>
#include <drm/drm_gem_atomic_helper.h>
#include <drm/drm_gem_framebuffer_helper.h>
#include <drm/drm_managed.h>
#include <drm/drm_modeset_helper_vtables.h>
#include <drm/drm_probe_helper.h>
#include <drm/drm_simple_kms_helper.h>
#include <drm/drm_vblank.h>
#include <drm/drm_vblank_helper.h>

#include "h726-svp.h"
#include "h726-hdr-hist.h"

static bool video;
module_param(video, bool, 0444);
MODULE_PARM_DESC(video, "Experimental HY320F 1080p SDR NV12 plane");

/* Fixed capture-derived profile for a separate supervised HDR pattern test.
 * It does not implement general HDR metadata or dynamic tone mapping.
 */
static bool hdr_reference;
module_param(hdr_reference, bool, 0444);
MODULE_PARM_DESC(hdr_reference, "Opt-in fixed HDR10 reference; requires video and explicit BT.2020 limited input");

/* Explicit laboratory opt-in: reading the debugfs node latches the meter.
 * Android's PQ thread is absent; the SVP mutex serializes Linux ownership.
 */
static bool hdr_histogram;
module_param(hdr_histogram, bool, 0444);
MODULE_PARM_DESC(hdr_histogram, "Opt-in owned HDR meter latch diagnostic; requires hdr_reference");

/* Default retains the hardware-tested buffer hold. Shorter holds are for
 * supervised timing experiments only, not an established flip guarantee.
 */
static unsigned int video_hold_ms = 40;

static int h726_set_video_hold(const char *value, const struct kernel_param *kp)
{
	unsigned int parsed;
	int ret = kstrtouint(value, 0, &parsed);

	if (ret)
		return ret;
	if (parsed > 80)
		return -ERANGE;
	WRITE_ONCE(*(unsigned int *)kp->arg, parsed);
	return 0;
}

static const struct kernel_param_ops h726_video_hold_ops = {
	.set = h726_set_video_hold,
	.get = param_get_uint,
};
module_param_cb(video_hold_ms, &h726_video_hold_ops, &video_hold_ms, 0644);
MODULE_PARM_DESC(video_hold_ms, "Experimental video buffer hold, 0..80 ms (default 40)");


#define AFBD_CTRL	0x140
#define AFBD_LATCH	0x144
#define AFBD_IRQ_STATUS	0x168
#define AFBD_IRQ_FRAME	BIT(1)
#define AFBD_STRIDE	0x170
#define AFBD_SIZE	0x174
#define AFBD_SRC	0x178

#define TG_LINE		0x00
#define TG_TOTAL	0x20
#define TG_ACTIVE	0x24
#define TG_VSYNC	0x30

#define TVDISP_PLL_CTRL	0x10c
#define TVDISP_PLL_LOCK	0x110
#define TVDISP_PLL_RST	0x118
#define TVDISP_PLL_N	0x134
#define TVDISP_PLL_MUX	0x138

#define PANEL_CRTC_TOTAL	0xd08

#define H726_BPP	4

struct h726_timing {
	u8 pll_n;
	u16 htotal;
	u16 vtotal;
	bool preferred;
};

/*
 * Panel modes keeping htotal=2200 fixed (matching boot SVP/LVDS timing),
 * with exact boot timing preferred so boot performs zero timing register writes.
 * f_pix = 24 MHz * (N + 1) / 14, 8-bit TG_VSYNC vfp <= 245.
 */
static const struct h726_timing h726_timings[] = {
	{ .pll_n = 87, .htotal = 2200, .vtotal = 1140, .preferred = true }, /* 60.150 Hz (boot) */
	{ .pll_n = 87, .htotal = 2200, .vtotal = 1143 },                    /* 59.992 Hz (60/30 fps) */
	{ .pll_n = 87, .htotal = 2200, .vtotal = 1144 },                    /* 59.940 Hz */
	{ .pll_n = 81, .htotal = 2200, .vtotal = 1278 },                    /* 49.997 Hz */
	{ .pll_n = 79, .htotal = 2200, .vtotal = 1299 },                    /* 47.989 Hz */
	{ .pll_n = 79, .htotal = 2200, .vtotal = 1300 },                    /* 47.952 Hz */
};

struct h726_afbd {
	struct drm_device drm;
	void __iomem *afbd;
	void __iomem *tg;
	void __iomem *tvdisp_top;
	void __iomem *panel_crtc;
	struct drm_plane plane;
	struct drm_plane video_plane;
	struct h726_svp *svp;
	struct drm_crtc crtc;
	struct drm_encoder encoder;
	struct drm_connector connector;
	struct drm_display_mode mode;
	u32 boot_src;
	u32 boot_tg_total;
	u32 boot_tg_vsync;
	u32 boot_crtc_total;
	u8 boot_pll_n;
	u8 cur_pll_n;
	u16 cur_htotal;
	u16 cur_vtotal;
	bool mode_switch_supported;
	u32 video_commits;
	u32 video_counter_before;
	u32 video_counter_after;
	u64 video_update_ns;
	int irq;
	unsigned long irq_window;
	unsigned int irq_count;
};

static inline struct h726_afbd *to_h726(struct drm_device *drm)
{
	return container_of(drm, struct h726_afbd, drm);
}

static const u32 h726_formats[] = {
	DRM_FORMAT_XRGB8888,
	DRM_FORMAT_ARGB8888,
};

/* Experimental video plane: fixed 1080p SDR, exclusive with the UI plane. */

static int h726_svp_init(struct h726_afbd *h, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct h726_svp *s;
	struct resource *res;

	if (hdr_histogram && !hdr_reference)
		return -EINVAL;
	if (!video)
		return hdr_reference ? -EINVAL : 0;
	if (!of_machine_is_compatible("magcubic,hy320f"))
		return -ENODEV;
	if (h->mode.hdisplay != H726_VIDEO_WIDTH ||
	    h->mode.vdisplay != H726_VIDEO_HEIGHT)
		return -EINVAL;
	/* Do not take over another owner's running video DMA. */
	if (readl(h->afbd + 0x060) & 1)
		return -EBUSY;
	s = devm_kzalloc(dev, sizeof(*s), GFP_KERNEL);
	if (!s)
		return -ENOMEM;
	s->regs = devm_platform_ioremap_resource_byname(pdev, "svp");
	if (IS_ERR(s->regs))
		return PTR_ERR(s->regs);
	/* The four gates are not exposed by our CCU subset yet. Map its
	 * registers non-exclusively and touch only these gate bits.

	 */
	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "svp-clocks");
	if (!res || resource_size(res) < 0xdbc)
		return -EINVAL;
	s->ccu = devm_ioremap(dev, res->start, resource_size(res));
	if (!s->ccu)
		return -ENOMEM;
	s->saved = devm_kcalloc(dev, ARRAY_SIZE(h726_svp_sdr),
				sizeof(*s->saved), GFP_KERNEL);
	if (!s->saved)
		return -ENOMEM;
	s->stores = dmam_alloc_coherent(dev, H726_SVP_STORE_SIZE,
				       &s->stores_dma, GFP_KERNEL);
	if (!s->stores)
		return -ENOMEM;
	if ((s->stores_dma & 0xf) ||
	    (u64)s->stores_dma + H726_SVP_STORE_SIZE > BIT_ULL(32))
		return -ERANGE;
	mutex_init(&s->lock);
	h->svp = s;
	dev_info(dev, "experimental NV12 plane, 16 MiB DMA stores at %pad\n",
		 &s->stores_dma);
	return 0;
}

static void h726_svp_start(struct h726_afbd *h)
{
	struct h726_svp *s = h->svp;
	unsigned int i;

	lockdep_assert_held(&s->lock);
	memset(s->stores, 0, H726_SVP_STORE_SIZE);
	dma_wmb();
	for (i = 0; i < ARRAY_SIZE(h726_svp_clocks); i++) {
		void __iomem *reg = s->ccu + h726_svp_clocks[i].offset;
		u32 value = readl(reg);

		s->clocks[i] = value & h726_svp_clocks[i].mask;
		writel(value | h726_svp_clocks[i].mask, reg);
		readl(reg);
	}
	/* Snapshot after ungating: gated blocks need not read back correctly. */
	for (i = 0; i < ARRAY_SIZE(h726_svp_sdr); i++)
		s->saved[i] = readl(s->regs + h726_svp_sdr[i].offset);
	for (i = 0; i < ARRAY_SIZE(h726_video_regs); i++)
		s->afbd[i] = readl(h->afbd + h726_video_regs[i]);
	for (i = 0; i < ARRAY_SIZE(h726_svp_sdr); i++) {
		const struct h726_svp_reg *r = &h726_svp_sdr[i];
		u32 value = r->value;

		if (r->dma)
			value = (value & 0xf0000000) |
				((lower_32_bits(s->stores_dma) >> 4) +
				 (value & 0x0fffffff));
		if (readl(s->regs + r->offset) != value)
			writel(value, s->regs + r->offset);
	}
	/* Every HDR offset is already covered by the saved SDR register set.
	 * The generator rejects DMA, statistics and uncaptured addresses.
	 */
	if (hdr_reference)
		for (i = 0; i < ARRAY_SIZE(h726_svp_hdr_reference); i++) {
			const struct h726_svp_reg *r = &h726_svp_hdr_reference[i];

			writel(r->value, s->regs + r->offset);
		}
	s->histogram_poisoned = false;
	s->active = true;
}

static void h726_svp_stop(struct h726_afbd *h)
{
	struct h726_svp *s = h->svp;
	int i;

	if (!s)
		return;
	mutex_lock(&s->lock);
	if (!s->active)
		goto out;
	/* Stop fetching frames before restoring the pipeline and its clocks. */
	writel(0, h->afbd + 0x070);
	writel(0, h->afbd + 0x060);
	writel(readl(h->afbd + 0x010) & ~3, h->afbd + 0x010);
	writel(1, h->afbd + 0x014);
	readl(h->afbd + 0x010);
	msleep(40);
	for (i = ARRAY_SIZE(h726_svp_sdr) - 1; i >= 0; i--)
		writel(s->saved[i], s->regs + h726_svp_sdr[i].offset);
	for (i = ARRAY_SIZE(h726_video_regs) - 1; i >= 0; i--)
		writel(s->afbd[i], h->afbd + h726_video_regs[i]);
	writel(1, h->afbd + 0x014);
	writel(1, h->afbd + AFBD_LATCH);
	/* MA enables have been restored; allow in-flight transactions to drain. */
	msleep(40);
	for (i = ARRAY_SIZE(h726_svp_clocks) - 1; i >= 0; i--) {
		void __iomem *reg = s->ccu + h726_svp_clocks[i].offset;

		writel((readl(reg) & ~h726_svp_clocks[i].mask) |
		       s->clocks[i], reg);
		readl(reg);
	}
	s->active = false;
out:
	mutex_unlock(&s->lock);
}

static int h726_video_atomic_check(struct drm_plane *plane,
				   struct drm_atomic_state *state)
{
	struct drm_plane_state *ps = drm_atomic_get_new_plane_state(state, plane);
	struct drm_crtc_state *cs = NULL;
	struct drm_framebuffer *fb = ps->fb;
	unsigned int i;
	int ret;

	if (ps->crtc)
		cs = drm_atomic_get_new_crtc_state(state, ps->crtc);
	ret = drm_atomic_helper_check_plane_state(ps, cs, DRM_PLANE_NO_SCALING,
						DRM_PLANE_NO_SCALING, false, false);
	if (ret || !fb || !ps->crtc)
		return ret;
	if (!ps->visible || ps->src.x1 || ps->src.y1 ||
	    drm_rect_width(&ps->src) != (H726_VIDEO_WIDTH << 16) ||
	    drm_rect_height(&ps->src) != (H726_VIDEO_HEIGHT << 16) ||
	    fb->format->format != DRM_FORMAT_NV12 ||
	    fb->width != H726_VIDEO_WIDTH || fb->height != H726_VIDEO_HEIGHT ||
	    fb->modifier != DRM_FORMAT_MOD_LINEAR ||
	    fb->pitches[0] != H726_VIDEO_WIDTH ||
	    fb->pitches[1] != H726_VIDEO_WIDTH)
		return -EINVAL;
	if (ps->color_encoding != (hdr_reference ? DRM_COLOR_YCBCR_BT2020 :
				  DRM_COLOR_YCBCR_BT709) ||
	    ps->color_range != DRM_COLOR_YCBCR_LIMITED_RANGE)
		return -EINVAL;
	for (i = 0; i < 2; i++) {
		struct drm_gem_dma_object *obj = drm_fb_dma_get_gem_obj(fb, i);
		u64 bytes = H726_VIDEO_WIDTH * (H726_VIDEO_PADDED_HEIGHT >> i);
		u64 end = (u64)fb->offsets[i] + bytes;
		u64 addr = (u64)obj->dma_addr + fb->offsets[i];

		/* Test 5 used padded 1088/544-line stores. Require their full
		 * allocation even though only 1080/540 lines are displayed.

		 */
		if (end > obj->base.size || (addr & 0xf) ||
		    addr + bytes > BIT_ULL(32))
			return -EINVAL;
	}
	return 0;
}

static void h726_video_atomic_update(struct drm_plane *plane,
				     struct drm_atomic_state *state)
{
	struct h726_afbd *h = to_h726(plane->dev);
	struct drm_plane_state *ps = drm_atomic_get_new_plane_state(state, plane);
	dma_addr_t y, uv;
	unsigned int i, hold = READ_ONCE(video_hold_ms);
	u64 started = ktime_get_ns();

	if (!ps->fb || !ps->visible)
		return;
	mutex_lock(&h->svp->lock);
	WRITE_ONCE(h->video_counter_before, readl(h->afbd + 0x0f0));
	if (!h->svp->active)
		h726_svp_start(h);
	y = drm_fb_dma_get_gem_addr(ps->fb, ps, 0);
	uv = drm_fb_dma_get_gem_addr(ps->fb, ps, 1);
	/* The first version uses all eight queue slots for the same frame.
	 * Plane state/fences retain its GEM object until the flip completes.

	 */
	writel(0x80000020, h->afbd + 0x000);
	writel(0x03000013, h->afbd + 0x010);
	writel(0x00080808, h->afbd + 0x034);
	writel(H726_VIDEO_WIDTH, h->afbd + 0x040);
	writel(H726_VIDEO_WIDTH, h->afbd + 0x044);
	writel((H726_VIDEO_HEIGHT << 16) | H726_VIDEO_WIDTH, h->afbd + 0x048);
	writel(((H726_VIDEO_HEIGHT / 2) << 16) | H726_VIDEO_WIDTH,
	       h->afbd + 0x04c);
	dma_wmb();
	for (i = 0; i < 8; i++) {
		writel(lower_32_bits(y), h->afbd + 0x074 + 4 * i);
		writel(lower_32_bits(uv), h->afbd + 0x098 + 4 * i);
	}
	writel(0, h->afbd + 0x094);
	writel(0, h->afbd + 0x0b8);
	writel(0x10, h->afbd + 0x038);
	writel(0x11, h->afbd + 0x064);
	/* Test 5: missing this latch left the running queue disconnected. */
	writel(1, h->afbd + 0x014);
	writel(1, h->afbd + 0x060);
	writel(0x01000000, h->afbd + 0x068);
	writel(1, h->afbd + 0x070);
	readl(h->afbd + 0x070);
	/* Video buffering has not yet been correlated with the UI IRQ. Keep
	 * the old frame pinned for the configured hold before helper cleanup.

	 */
	if (hold)
		msleep(hold);
	WRITE_ONCE(h->video_counter_after, readl(h->afbd + 0x0f0));
	WRITE_ONCE(h->video_update_ns, ktime_get_ns() - started);
	WRITE_ONCE(h->video_commits, h->video_commits + 1);
	mutex_unlock(&h->svp->lock);
}

static void h726_video_atomic_disable(struct drm_plane *plane,
				      struct drm_atomic_state *state)
{
	h726_svp_stop(to_h726(plane->dev));
}

static const struct drm_plane_helper_funcs h726_video_helper_funcs = {
	.prepare_fb = drm_gem_plane_helper_prepare_fb,
	.atomic_check = h726_video_atomic_check,
	.atomic_update = h726_video_atomic_update,
	.atomic_disable = h726_video_atomic_disable,
};

/* Plane */

static int h726_plane_atomic_check(struct drm_plane *plane,
				   struct drm_atomic_state *state)
{
	struct drm_plane_state *new = drm_atomic_get_new_plane_state(state, plane);
	struct drm_crtc_state *crtc_state = NULL;

	if (new->crtc)
		crtc_state = drm_atomic_get_new_crtc_state(state, new->crtc);

	/* Full screen, no scaling, no positioning: AFBD scans one buffer. */
	return drm_atomic_helper_check_plane_state(new, crtc_state,
						   DRM_PLANE_NO_SCALING,
						   DRM_PLANE_NO_SCALING,
						   false, true);
}

static void h726_plane_atomic_update(struct drm_plane *plane,
				     struct drm_atomic_state *state)
{
	struct h726_afbd *h = to_h726(plane->dev);
	struct drm_plane_state *new = drm_atomic_get_new_plane_state(state, plane);
	struct drm_framebuffer *fb = new->fb;
	u32 w, hgt;
	dma_addr_t addr;

	if (!fb || !new->visible)
		return;

	addr = drm_fb_dma_get_gem_addr(fb, new, 0);
	w = drm_rect_width(&new->src) >> 16;
	hgt = drm_rect_height(&new->src) >> 16;

	writel(fb->pitches[0] & 0xffff, h->afbd + AFBD_STRIDE);
	writel(((w * H726_BPP) & 0x1fff) | (hgt << 16), h->afbd + AFBD_SIZE);
	writel(lower_32_bits(addr), h->afbd + AFBD_SRC);
	/* Shadow registers: the new address is scanned only after the latch
	 * (bit0 self-clears). Without it the boot logo buffer stays on
	 * screen (seen 2026-11-10).

	 */
	writel(readl(h->afbd + AFBD_CTRL) | 1, h->afbd + AFBD_CTRL);
	writel(1, h->afbd + AFBD_LATCH);
}

static void h726_plane_atomic_disable(struct drm_plane *plane,
				      struct drm_atomic_state *state)
{
	struct h726_afbd *h = to_h726(plane->dev);

	writel(readl(h->afbd + AFBD_CTRL) & ~1, h->afbd + AFBD_CTRL);
	writel(1, h->afbd + AFBD_LATCH);
}

static const struct drm_plane_helper_funcs h726_plane_helper_funcs = {
	.prepare_fb = drm_gem_plane_helper_prepare_fb,
	.atomic_check = h726_plane_atomic_check,
	.atomic_disable = h726_plane_atomic_disable,
	.atomic_update = h726_plane_atomic_update,
};

static const struct drm_plane_funcs h726_plane_funcs = {
	.update_plane = drm_atomic_helper_update_plane,
	.disable_plane = drm_atomic_helper_disable_plane,
	.destroy = drm_plane_cleanup,
	.reset = drm_atomic_helper_plane_reset,
	.atomic_duplicate_state = drm_atomic_helper_plane_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_plane_destroy_state,
};

/* CRTC */

static const struct h726_timing *
h726_find_timing(const struct h726_afbd *h, const struct drm_display_mode *mode)
{
	size_t i;

	if (!h->mode_switch_supported)
		return NULL;
	if (mode->hdisplay != h->mode.hdisplay ||
	    mode->vdisplay != h->mode.vdisplay)
		return NULL;

	for (i = 0; i < ARRAY_SIZE(h726_timings); i++) {
		const struct h726_timing *t = &h726_timings[i];

		if (mode->htotal == t->htotal && mode->vtotal == t->vtotal)
			return t;
	}
	return NULL;
}

static void h726_fill_mode(struct drm_display_mode *m, u16 hact, u16 vact,
			   const struct h726_timing *t)
{
	u64 clk_hz = DIV_ROUND_CLOSEST_ULL(24000000ULL * (t->pll_n + 1), 14);

	memset(m, 0, sizeof(*m));
	m->hdisplay = hact;
	m->hsync_start = t->htotal - 120;
	m->hsync_end = t->htotal - 80;
	m->htotal = t->htotal;
	m->vdisplay = vact;
	m->vsync_start = t->vtotal - 40;
	m->vsync_end = t->vtotal - 30;
	m->vtotal = t->vtotal;
	m->clock = DIV_ROUND_CLOSEST_ULL(clk_hz, 1000);
	m->type = DRM_MODE_TYPE_DRIVER |
		  (t->preferred ? DRM_MODE_TYPE_PREFERRED : 0);
	drm_mode_set_name(m);
}

static int h726_apply_pll_n(struct h726_afbd *h, u8 target_n)
{
	u32 mux = readl(h->tvdisp_top + TVDISP_PLL_MUX);
	u32 cur = (~mux) & 1U;
	u32 nxt = 1U - cur;
	u32 pll_n = readl(h->tvdisp_top + TVDISP_PLL_N);
	u32 cur_n = (pll_n >> (8U * cur)) & 0xffU;
	u32 gate_bit = BIT(8 + nxt);
	u32 rst_bit = BIT(8 + nxt);
	u32 lock_bit = BIT(14 + nxt);
	u32 ctrl, rst, lock;
	int ret;

	if (cur_n == target_n)
		return 0;

	ctrl = readl(h->tvdisp_top + TVDISP_PLL_CTRL);
	if (!(ctrl & BIT(nxt))) {
		dev_warn(h->drm.dev, "tvdisp PLL%u not enabled (ctrl=%08x)\n",
			 nxt, ctrl);
		return -EIO;
	}

	if (nxt == 0)
		pll_n = (pll_n & ~0xffU) | target_n;
	else
		pll_n = (pll_n & ~0xff00U) | ((u32)target_n << 8);
	writel(pll_n, h->tvdisp_top + TVDISP_PLL_N);

	writel(ctrl & ~gate_bit, h->tvdisp_top + TVDISP_PLL_CTRL);
	rst = readl(h->tvdisp_top + TVDISP_PLL_RST);
	writel(rst & ~rst_bit, h->tvdisp_top + TVDISP_PLL_RST);
	writel(rst | rst_bit, h->tvdisp_top + TVDISP_PLL_RST);
	udelay(75);

	ret = readl_poll_timeout_atomic(h->tvdisp_top + TVDISP_PLL_LOCK, lock,
					lock & lock_bit, 10, 2000);
	writel(readl(h->tvdisp_top + TVDISP_PLL_CTRL) | gate_bit,
	       h->tvdisp_top + TVDISP_PLL_CTRL);
	if (ret) {
		dev_warn(h->drm.dev, "tvdisp PLL%u lock timeout (N=%u, lock=%08x)\n",
			 nxt, target_n, lock);
		return ret;
	}

	mux |= BIT(2);
	writel(mux, h->tvdisp_top + TVDISP_PLL_MUX);
	if (nxt == 0)
		mux |= BIT(0);
	else
		mux &= ~BIT(0);
	writel(mux, h->tvdisp_top + TVDISP_PLL_MUX);
	return 0;
}

static void h726_apply_mode(struct h726_afbd *h, const struct h726_timing *t)
{
	if (t->pll_n == h->cur_pll_n &&
	    t->htotal == h->cur_htotal &&
	    t->vtotal == h->cur_vtotal)
		return;

	if (t->pll_n != h->cur_pll_n && h726_apply_pll_n(h, t->pll_n) == 0)
		h->cur_pll_n = t->pll_n;

	if (t->htotal != h->cur_htotal || t->vtotal != h->cur_vtotal) {
		u32 vfp = t->vtotal - h->mode.vdisplay - 40;

		writel(((u32)(t->vtotal - 1) << 16) | (t->htotal - 1),
		       h->panel_crtc + PANEL_CRTC_TOTAL);
		writel(((u32)t->vtotal << 16) | t->htotal, h->tg + TG_TOTAL);
		writel(BIT(31) | ((vfp & 0xffU) << 16) | ((vfp + 10) & 0xffU),
		       h->tg + TG_VSYNC);
		h->cur_htotal = t->htotal;
		h->cur_vtotal = t->vtotal;
	}
	dev_dbg(h->drm.dev, "mode: N=%u total=%ux%u\n",
		t->pll_n, t->htotal, t->vtotal);
}

static void h726_restore_boot_timing(struct h726_afbd *h)
{
	if (!h->mode_switch_supported)
		return;
	if (h->cur_pll_n == h->boot_pll_n &&
	    h->cur_htotal == h->mode.htotal &&
	    h->cur_vtotal == h->mode.vtotal)
		return;
	h726_apply_pll_n(h, h->boot_pll_n);
	writel(h->boot_crtc_total, h->panel_crtc + PANEL_CRTC_TOTAL);
	writel(h->boot_tg_total, h->tg + TG_TOTAL);
	writel(h->boot_tg_vsync, h->tg + TG_VSYNC);
	h->cur_pll_n = h->boot_pll_n;
	h->cur_htotal = h->mode.htotal;
	h->cur_vtotal = h->mode.vtotal;
}

static void h726_crtc_atomic_enable(struct drm_crtc *crtc,
				    struct drm_atomic_state *state)
{
	struct h726_afbd *h = to_h726(crtc->dev);
	struct drm_crtc_state *cs = drm_atomic_get_new_crtc_state(state, crtc);

	if (h->mode_switch_supported && cs) {
		const struct h726_timing *t = h726_find_timing(h, &cs->adjusted_mode);

		if (t) {
			h726_apply_mode(h, t);
			drm_calc_timestamping_constants(crtc, &cs->adjusted_mode);
		}
	}
	drm_crtc_vblank_atomic_enable(crtc, state);
}

static void h726_crtc_atomic_disable(struct drm_crtc *crtc,
				     struct drm_atomic_state *state)
{
	h726_svp_stop(to_h726(crtc->dev));
	drm_crtc_vblank_atomic_disable(crtc, state);
}


static enum drm_mode_status h726_crtc_mode_valid(struct drm_crtc *crtc,
						 const struct drm_display_mode *mode)
{
	struct h726_afbd *h = to_h726(crtc->dev);

	if (h->mode_switch_supported)
		return h726_find_timing(h, mode) ? MODE_OK : MODE_BAD;

	if (mode->hdisplay != h->mode.hdisplay ||
	    mode->vdisplay != h->mode.vdisplay)
		return MODE_BAD;
	return MODE_OK;
}

static int h726_crtc_atomic_check(struct drm_crtc *crtc,
				  struct drm_atomic_state *state)
{
	struct drm_crtc_state *cs = drm_atomic_get_new_crtc_state(state, crtc);
	struct h726_afbd *h = to_h726(crtc->dev);
	u32 primary = drm_plane_mask(&h->plane);
	u32 nv12 = h->svp ? drm_plane_mask(&h->video_plane) : 0;

	/* The SDR profile switches the entire pipeline. Blending with the
	 * UI has not been validated: accept exactly one plane at a time.

	 */
	if (cs->active && (!(cs->plane_mask & (primary | nv12)) ||
	    ((cs->plane_mask & primary) && (cs->plane_mask & nv12))))
		return -EINVAL;
	if (cs->active && h->mode_switch_supported &&
	    !h726_find_timing(h, &cs->adjusted_mode))
		return -EINVAL;
	return 0;
}

static const struct drm_crtc_helper_funcs h726_crtc_helper_funcs = {
	.mode_valid = h726_crtc_mode_valid,
	.atomic_check = h726_crtc_atomic_check,
	.atomic_flush = drm_crtc_vblank_atomic_flush,
	.atomic_enable = h726_crtc_atomic_enable,
	.atomic_disable = h726_crtc_atomic_disable,
};

static const struct drm_crtc_funcs h726_crtc_funcs = {
	.reset = drm_atomic_helper_crtc_reset,
	.destroy = drm_crtc_cleanup,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
	DRM_CRTC_VBLANK_TIMER_FUNCS,
};

static int h726_enable_vblank(struct drm_crtc *crtc)
{
	struct h726_afbd *h = to_h726(crtc->dev);

	/* Drop the event that latched while nobody listened. */
	writel(AFBD_IRQ_FRAME, h->afbd + AFBD_IRQ_STATUS);
	enable_irq(h->irq);
	return 0;
}

static void h726_disable_vblank(struct drm_crtc *crtc)
{
	disable_irq_nosync(to_h726(crtc->dev)->irq);
}

static const struct drm_crtc_funcs h726_crtc_irq_funcs = {
	.reset = drm_atomic_helper_crtc_reset,
	.destroy = drm_crtc_cleanup,
	.set_config = drm_atomic_helper_set_config,
	.page_flip = drm_atomic_helper_page_flip,
	.atomic_duplicate_state = drm_atomic_helper_crtc_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_crtc_destroy_state,
	.enable_vblank = h726_enable_vblank,
	.disable_vblank = h726_disable_vblank,
};

static irqreturn_t h726_irq(int irq, void *data)
{
	struct h726_afbd *h = data;
	u32 status = readl(h->afbd + AFBD_IRQ_STATUS);

	if (!status)
		return IRQ_NONE;
	writel(status, h->afbd + AFBD_IRQ_STATUS);

	/* A frame event comes every 16.6 ms; far more means the ack does not
	 * take. Mask the line rather than lock up the CPU.

	 */
	if (time_after(jiffies, h->irq_window)) {
		h->irq_window = jiffies + HZ;
		h->irq_count = 0;
	}
	if (++h->irq_count > 1000) {
		disable_irq_nosync(irq);
		dev_err_ratelimited(h->drm.dev,
				    "vblank interrupt storm (status %08x), masked\n", status);
		return IRQ_HANDLED;
	}

	if (status & AFBD_IRQ_FRAME)
		drm_crtc_handle_vblank(&h->crtc);
	return IRQ_HANDLED;
}

static int h726_video_debug(struct seq_file *m, void *unused)
{
	struct drm_debugfs_entry *entry = m->private;
	struct drm_device *drm = entry->dev;
	struct h726_afbd *h = to_h726(drm);
	int idx;

	if (!drm_dev_enter(drm, &idx))
		return -ENODEV;
	seq_printf(m, "enabled=%u active=%u vblank=%s hold_ms=%u\n",
		   !!h->svp, h->svp ? READ_ONCE(h->svp->active) : 0,
		   h->irq ? "irq" : "timer", READ_ONCE(video_hold_ms));
	seq_printf(m, "commits=%u last_update_ns=%llu afbd_counter_before=%u after=%u\n",
		   READ_ONCE(h->video_commits), READ_ONCE(h->video_update_ns),
		   READ_ONCE(h->video_counter_before), READ_ONCE(h->video_counter_after));
	drm_dev_exit(idx);
	return 0;
}

/* All calls below hold the SVP lock, after opt-in and active-owner checks. */
static int h726_hist_read32(void *context, hdr_u32 address, hdr_u32 *value)
{
	struct h726_svp *s = context;
	bool allowed;

	lockdep_assert_held(&s->lock);
	allowed = address == H726_HDR_METER_CONTROL || address == 0x0504011c ||
		  address == 0x05040120 || address == 0x05040180 ||
		  address == 0x050401c0 ||
		  (address >= 0x05080000 && address < 0x05080400);
	if (!s->active || !allowed || (address & 3))
		return -EACCES;
	*value = readl(s->regs + address - H726_SVP_BASE);
	return 0;
}

static int h726_hist_update32(void *context, hdr_u32 address,
			      hdr_u32 mask, hdr_u32 value)
{
	struct h726_svp *s = context;
	void __iomem *reg;
	u32 before;

	lockdep_assert_held(&s->lock);
	if (!s->active || address != H726_HDR_METER_CONTROL ||
	    mask != H726_HDR_HIST_FREEZE || (value & ~mask))
		return -EACCES;
	reg = s->regs + address - H726_SVP_BASE;
	before = readl(reg);
	writel((before & ~mask) | value, reg);
	return (readl(reg) & mask) == value ? 0 : -EIO;
}

/* Reading explicitly opts into the native latch/release protocol. No
 * automatic polling, tone-curve update, DMA or other register writes occur.
 */
static int h726_hdr_histogram_debug(struct seq_file *m, void *unused)
{
	struct drm_debugfs_entry *entry = m->private;
	struct drm_device *drm = entry->dev;
	struct h726_afbd *h = to_h726(drm);
	struct h726_hdr_histogram *sample;
	struct h726_hdr_hist_reader io = { 0 };
	struct h726_svp *s = h->svp;
	u64 total = 0, sampled_ns;
	unsigned int i;
	int ret, qualify, idx;

	if (!capable(CAP_SYS_ADMIN) || !hdr_histogram || !hdr_reference || !s)
		return -EACCES;
	if (!drm_dev_enter(drm, &idx))
		return -ENODEV;
	sample = kzalloc(sizeof(*sample), GFP_KERNEL);
	if (!sample) {
		ret = -ENOMEM;
		goto exit;
	}
	ret = mutex_lock_interruptible(&s->lock);
	if (ret)
		goto free;
	if (!s->active) {
		ret = -EAGAIN;
		goto unlock;
	}
	io.context = s;
	io.meter_owned = 1;
	io.histogram_owned = 1;
	io.poisoned = s->histogram_poisoned;
	io.read32 = h726_hist_read32;
	io.update32 = h726_hist_update32;
	ret = h726_hdr_read_histogram(&io, sample);
	s->histogram_poisoned = io.poisoned;
	if (ret)
		goto unlock;
	sampled_ns = ktime_get_ns();
unlock:
	mutex_unlock(&s->lock);
	if (ret)
		goto free;
	qualify = h726_hdr_qualify_histogram(sample, H726_VIDEO_WIDTH,
					 H726_VIDEO_PADDED_HEIGHT);
	for (i = 0; i < 256; i++)
		total += sample->bins[i];
	seq_printf(m, "{\"schema\":1,\"sampled_monotonic_ns\":%llu,", sampled_ns);
	seq_puts(m, "\"owned_latch_protocol\":true,\"hardware_coherence_verified\":false,");
	seq_printf(m, "\"width\":%u,\"height\":%u,\"x_start\":%u,\"y_start\":%u,",
		   sample->width, sample->height, sample->x_start, sample->y_start);
	seq_printf(m, "\"max_code\":%u,\"scene_change\":%u,\"sum\":%llu,\"qualification\":%d,",
		   sample->max_code, sample->scene_change, total, qualify);
	seq_puts(m, "\"bins\":[");
	for (i = 0; i < 256; i++)
		seq_printf(m, "%s%u", i ? "," : "", sample->bins[i]);
	seq_puts(m, "]}\n");
free:
	kfree(sample);
exit:
	drm_dev_exit(idx);
	return ret;
}

/* Connector: the fixed LVDS panel */

static int h726_connector_get_modes(struct drm_connector *connector)
{
	struct h726_afbd *h = to_h726(connector->dev);
	struct drm_display_mode *mode;
	size_t i;
	int count = 0;

	if (h->mode_switch_supported) {
		for (i = 0; i < ARRAY_SIZE(h726_timings); i++) {
			mode = drm_mode_create(connector->dev);
			if (!mode)
				break;
			h726_fill_mode(mode, h->mode.hdisplay, h->mode.vdisplay,
				       &h726_timings[i]);
			drm_mode_probed_add(connector, mode);
			count++;
		}
		if (count)
			return count;
	}

	mode = drm_mode_duplicate(connector->dev, &h->mode);
	if (!mode)
		return 0;
	mode->type |= DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_probed_add(connector, mode);
	return 1;
}

static const struct drm_connector_helper_funcs h726_connector_helper_funcs = {
	.get_modes = h726_connector_get_modes,
};

static const struct drm_connector_funcs h726_connector_funcs = {
	.reset = drm_atomic_helper_connector_reset,
	.fill_modes = drm_helper_probe_single_connector_modes,
	.destroy = drm_connector_cleanup,
	.atomic_duplicate_state = drm_atomic_helper_connector_duplicate_state,
	.atomic_destroy_state = drm_atomic_helper_connector_destroy_state,
};

static const struct drm_mode_config_funcs h726_mode_config_funcs = {
	.fb_create = drm_gem_fb_create,
	.atomic_check = drm_atomic_helper_check,
	.atomic_commit = drm_atomic_helper_commit,
};

DEFINE_DRM_GEM_DMA_FOPS(h726_fops);

static const struct drm_driver h726_driver = {
	.driver_features = DRIVER_MODESET | DRIVER_GEM | DRIVER_ATOMIC,
	.fops = &h726_fops,
	DRM_GEM_DMA_DRIVER_OPS,
	DRM_FBDEV_DMA_DRIVER_OPS,
	/*
	 * Mesa pairs a display-only KMS device with a render-only GPU
	 * (Panfrost) through "kmsro", keyed by the DRM driver name. It knows
	 * sun4i-drm, not us; reusing that name lets stock Mesa drive the
	 * Mali on this display without a Mesa rebuild.
	 */
	.name = "sun4i-drm",
	.desc = "Allwinner H726 AFBD scanout (boot pipeline takeover)",
	.major = 1,
	.minor = 0,
};

static int h726_read_mode(struct h726_afbd *h, struct device *dev)
{
	struct drm_display_mode *m = &h->mode;
	u32 total = readl(h->tg + TG_TOTAL);
	u32 active = readl(h->tg + TG_ACTIVE);
	u32 htotal = total & 0xffff, vtotal = total >> 16;
	u32 hact = active & 0xffff, vact = active >> 16;
	u32 clk = 150480000;

	of_property_read_u32(dev->of_node, "clock-frequency", &clk);

	if (!hact || !vact || htotal < hact + 120 || vtotal < vact + 40) {
		dev_err(dev, "timing generator not running (total %08x active %08x)\n",
			total, active);
		return -ENODEV;
	}

	/* Sync/back porch as in the vendor panel node: hsync 40, hbp 80,
	 * vsync 10, vbp 30; the rest of the blanking is front porch.

	 */
	m->hdisplay = hact;
	m->hsync_start = htotal - 120;
	m->hsync_end = htotal - 80;
	m->htotal = htotal;
	m->vdisplay = vact;
	m->vsync_start = vtotal - 40;
	m->vsync_end = vtotal - 30;
	m->vtotal = vtotal;
	m->clock = clk / 1000;
	m->type = DRM_MODE_TYPE_DRIVER | DRM_MODE_TYPE_PREFERRED;
	drm_mode_set_name(m);

	dev_info(dev, "boot pipeline: %ux%u, total %ux%u, %u kHz (%u Hz)\n",
		 hact, vact, htotal, vtotal, m->clock,
		 DIV_ROUND_CLOSEST(clk, htotal * vtotal));
	return 0;
}

static int h726_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	struct h726_afbd *h;
	struct drm_device *drm;
	struct resource *res;
	u32 ctrl;
	int ret;

	h = devm_drm_dev_alloc(dev, &h726_driver, struct h726_afbd, drm);
	if (IS_ERR(h))
		return PTR_ERR(h);
	drm = &h->drm;

	h->afbd = devm_platform_ioremap_resource_byname(pdev, "afbd");
	if (IS_ERR(h->afbd))
		return PTR_ERR(h->afbd);
	h->tg = devm_platform_ioremap_resource_byname(pdev, "timing");
	if (IS_ERR(h->tg))
		return PTR_ERR(h->tg);

	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "tvdisp-top");
	if (res) {
		h->tvdisp_top = devm_ioremap_resource(dev, res);
		if (IS_ERR(h->tvdisp_top))
			return PTR_ERR(h->tvdisp_top);
	}
	res = platform_get_resource_byname(pdev, IORESOURCE_MEM, "panel-crtc");
	if (res && resource_size(res) >= PANEL_CRTC_TOTAL + 4) {
		/* Non-exclusive map so "svp" (0x05000000..0x05310000) can
		 * also claim its range when video=1 is enabled.
		 */
		h->panel_crtc = devm_ioremap(dev, res->start, resource_size(res));
		if (!h->panel_crtc)
			return -ENOMEM;
	}

	ctrl = readl(h->afbd + AFBD_CTRL);
	if (!(ctrl & 1)) {
		dev_err(dev, "AFBD not enabled by the boot loader (CTRL %08x)\n", ctrl);
		return -ENODEV;
	}
	h->boot_src = readl(h->afbd + AFBD_SRC);

	ret = h726_read_mode(h, dev);
	if (ret)
		return ret;

	if (h->tvdisp_top && h->panel_crtc &&
	    h->mode.hdisplay == H726_VIDEO_WIDTH &&
	    h->mode.vdisplay == H726_VIDEO_HEIGHT) {
		u32 cur = (~readl(h->tvdisp_top + TVDISP_PLL_MUX)) & 1U;

		h->boot_pll_n = (readl(h->tvdisp_top + TVDISP_PLL_N) >>
				 (8U * cur)) & 0xffU;
		h->boot_tg_total = readl(h->tg + TG_TOTAL);
		h->boot_tg_vsync = readl(h->tg + TG_VSYNC);
		h->boot_crtc_total = readl(h->panel_crtc + PANEL_CRTC_TOTAL);
		h->cur_pll_n = h->boot_pll_n;
		h->cur_htotal = h->mode.htotal;
		h->cur_vtotal = h->mode.vtotal;
		h->mode_switch_supported = true;
		dev_info(dev, "panel refresh switching enabled (boot PLL N=%u)\n",
			 h->boot_pll_n);
	}

	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;

	ret = h726_svp_init(h, pdev);
	if (ret)
		return ret;

	ret = drmm_mode_config_init(drm);
	if (ret)
		return ret;
	drm->mode_config.min_width = h->mode.hdisplay;
	drm->mode_config.max_width = h->mode.hdisplay;
	drm->mode_config.min_height = h->mode.vdisplay;
	drm->mode_config.max_height = h->mode.vdisplay;
	drm->mode_config.preferred_depth = 24;
	drm->mode_config.funcs = &h726_mode_config_funcs;

	ret = drm_universal_plane_init(drm, &h->plane, 1, &h726_plane_funcs,
				       h726_formats, ARRAY_SIZE(h726_formats),
				       NULL, DRM_PLANE_TYPE_PRIMARY, NULL);
	if (ret)
		return ret;
	drm_plane_helper_add(&h->plane, &h726_plane_helper_funcs);
	if (h->svp) {
		static const u32 formats[] = { DRM_FORMAT_NV12 };
		static const u64 modifiers[] = { DRM_FORMAT_MOD_LINEAR,
						 DRM_FORMAT_MOD_INVALID };

		ret = drm_universal_plane_init(drm, &h->video_plane, 1,
					       &h726_plane_funcs, formats,
					       ARRAY_SIZE(formats), modifiers,
					       DRM_PLANE_TYPE_OVERLAY, "SVP video");
		if (ret)
			return ret;
		drm_plane_helper_add(&h->video_plane, &h726_video_helper_funcs);
		ret = drm_plane_create_color_properties(&h->video_plane,
				BIT(DRM_COLOR_YCBCR_BT709) |
				(hdr_reference ? BIT(DRM_COLOR_YCBCR_BT2020) : 0),
				BIT(DRM_COLOR_YCBCR_LIMITED_RANGE),
				DRM_COLOR_YCBCR_BT709, DRM_COLOR_YCBCR_LIMITED_RANGE);
		if (ret)
			return ret;
	}

	/* Until the video latch is correlated with a frame IRQ, use the
	 * existing timer fallback for this opt-in build. Disabling the UI
	 * channel must not strand atomic events on the UI-only interrupt.

	 */
	h->irq = h->svp ? 0 : platform_get_irq_optional(pdev, 0);
	if (h->irq == -EPROBE_DEFER)
		return h->irq;
	if (h->irq > 0) {
		writel(AFBD_IRQ_FRAME, h->afbd + AFBD_IRQ_STATUS);
		ret = devm_request_irq(dev, h->irq, h726_irq, IRQF_NO_AUTOEN,
				       dev_name(dev), h);
		if (ret) {
			dev_warn(dev, "vblank irq %d: %d, using the vblank timer\n",
				 h->irq, ret);
			h->irq = 0;
		}
	} else {
		h->irq = 0;
	}

	ret = drm_crtc_init_with_planes(drm, &h->crtc, &h->plane, NULL,
					h->irq ? &h726_crtc_irq_funcs : &h726_crtc_funcs,
					NULL);
	if (ret)
		return ret;
	drm_crtc_helper_add(&h->crtc, &h726_crtc_helper_funcs);

	ret = drm_simple_encoder_init(drm, &h->encoder, DRM_MODE_ENCODER_LVDS);
	if (ret)
		return ret;
	h->encoder.possible_crtcs = drm_crtc_mask(&h->crtc);

	ret = drm_connector_init(drm, &h->connector, &h726_connector_funcs,
				 DRM_MODE_CONNECTOR_LVDS);
	if (ret)
		return ret;
	drm_connector_helper_add(&h->connector, &h726_connector_helper_funcs);
	h->connector.status = connector_status_connected;
	ret = drm_connector_attach_encoder(&h->connector, &h->encoder);
	if (ret)
		return ret;

	ret = drm_vblank_init(drm, 1);
	if (ret)
		return ret;

	drm_mode_config_reset(drm);

	/* Replace simple-framebuffer on the boot logo buffer. */
	ret = aperture_remove_conflicting_devices(h->boot_src,
						  h->mode.vdisplay * h->mode.hdisplay * H726_BPP,
						  h726_driver.name);
	if (ret)
		dev_warn(dev, "could not remove boot framebuffer: %d\n", ret);

	platform_set_drvdata(pdev, drm);
	ret = drm_dev_register(drm, 0);
	if (ret)
		return ret;

	drm_debugfs_add_file(drm, "h726_video", h726_video_debug, NULL);
	if (hdr_histogram)
		drm_debugfs_add_file(drm, "h726_hdr_histogram_latched",
				     h726_hdr_histogram_debug, NULL);
	drm_client_setup(drm, NULL);
	dev_info(dev, "took over the boot display (AFBD SRC was %08x), vblank %s\n",
		 h->boot_src, h->irq ? "interrupt" : "timer");
	return 0;
}

static void h726_remove(struct platform_device *pdev)
{
	struct drm_device *drm = platform_get_drvdata(pdev);
	struct h726_afbd *h = to_h726(drm);

	drm_dev_unplug(drm);
	drm_atomic_helper_shutdown(drm);
	h726_svp_stop(h);
	h726_restore_boot_timing(h);
}

static void h726_shutdown(struct platform_device *pdev)
{
	struct drm_device *drm = platform_get_drvdata(pdev);
	struct h726_afbd *h = to_h726(drm);

	drm_atomic_helper_shutdown(drm);
	h726_svp_stop(h);
	h726_restore_boot_timing(h);

	/* Leave the logo buffer on screen for the next boot stage. */
	writel(readl(h->afbd + AFBD_CTRL) | 1, h->afbd + AFBD_CTRL);
	writel(h->boot_src, h->afbd + AFBD_SRC);
	writel(1, h->afbd + AFBD_LATCH);
}

static const struct of_device_id h726_of_match[] = {
	{ .compatible = "allwinner,sun50i-h726-afbd-kms" },
	{ }
};
MODULE_DEVICE_TABLE(of, h726_of_match);

static struct platform_driver h726_platform_driver = {
	.probe = h726_probe,
	.remove = h726_remove,
	.shutdown = h726_shutdown,
	.driver = {
		.name = "h726-afbd",
		.of_match_table = h726_of_match,
	},
};
module_platform_driver(h726_platform_driver);

MODULE_DESCRIPTION("Allwinner H726 AFBD boot-pipeline KMS driver");
MODULE_LICENSE("GPL");
