// SPDX-License-Identifier: GPL-2.0
/*
 * sun50i-h726-msp.c -- Allwinner H726 Trident/VS MSP audio DSP driver.
 *
 * Adapted from well0nez/allwinner-h713-linux (sun50i-h713-msp.c, GPL-2.0)
 * for the H726 (sun50iw15p1) register map and CCU audio island:
 *   - Mailbox:   0x06400000 (size 0x20)
 *   - AudIf:     0x06402000 (size 0x90)
 *   - Audio top: 0x06406000 (size 0x10)
 *   - CCU audio: 0x02001d48 (AUDIO_CPU, AUDIO_UMAC, AUDIO_IHB, DEMOD_BGR)
 *   - TVFE top:  0x06000000 (restored after audio island reset)
 *
 *   - AUDBRG:    0x06404000 (size 0x394, optional: the playback PCM)
 *
 * Brings up the audio island, downloads the vendor MSP DSP patch over the
 * mailbox (h726/msp-patch.bin) and builds the graph that feeds the internal
 * codec's INTER_I2S receiver from the DSP's I2SOUT1. The ALSA card
 * ("H726 MSP DSP") has switch, volume and mute controls and, when the DT
 * gives the audio bridge, one playback PCM: 48 kHz S16_LE stereo from a ring
 * in DRAM through the bridge's input stream 0 and the AUDIF transmitter
 * ABPO1 into the DSP's DECODER3, mixed with HDMI in MIXER2 (stock's path
 * 0x89 "HDMI2PCM_MIXED_TO_SPEAKER"). That is how stock plays every system
 * and app sound: through the DSP's DRC, tone control and PEQ, the same path
 * HDMI-in audio takes, instead of straight into the codec's DAC FIFO.
 *
 * The bridge part follows well0nez's H713 patch 0176 ("a playback PCM for
 * device sounds mixed into HDMI"), checked against the H726 snd_alsa_trid.ko:
 * same register layout at the new base, same ABPO frame word and clock.
 */

#define pr_fmt(fmt) "h726-msp: " fmt

#include <linux/bitfield.h>
#include <linux/bitops.h>
#include <linux/debugfs.h>
#include <linux/delay.h>
#include <linux/device.h>
#include <linux/dma-mapping.h>
#include <linux/err.h>
#include <linux/firmware.h>
#include <linux/interrupt.h>
#include <linux/io.h>
#include <linux/ktime.h>
#include <linux/mod_devicetable.h>
#include <linux/module.h>
#include <linux/mutex.h>
#include <linux/of.h>
#include <linux/of_reserved_mem.h>
#include <linux/platform_device.h>
#include <linux/seq_file.h>
#include <linux/slab.h>
#include <linux/spinlock.h>
#include <linux/timer.h>
#include <linux/uaccess.h>
#include <linux/unaligned.h>

#include <sound/control.h>
#include <sound/core.h>
#include <sound/initval.h>
#include <sound/pcm.h>
#include <sound/tlv.h>

#define MSP_FW_NAME		"h726/msp-patch.bin"
#define MSP_FW_MAGIC_ADDR	0x4d53
#define MSP_FW_MAGIC_VAL	0x504d

/* Mailbox window (0x06400000) */
#define MSP_MB_STATUS		0x00
#define MSP_MB_ROUTE		0x04
#define MSP_MB_DSP1_WRITE	0x0c
#define MSP_MB_DSP1_READ	0x10
#define MSP_ST_DSP1_WBUSY	BIT(4)
#define MSP_ST_DSP1_RREADY	BIT(5)
#define MSP_DATA_PENDING	BIT(31)
#define MSP_DATA_VALUE		0xffff
#define MSP_ROUTE_ON		0x002103ff

/* Audio top window (0x06406000) */
#define MSP_TOP_CTL		0x00
#define MSP_TOP_CTL_CLK		0x700
#define MSP_TOP_CFG		0x0c
#define MSP_TOP_CFG_KEEP	0xff000000
#define MSP_TOP_CFG_DIVIDERS	0x001a5e00
#define MSP_TOP_CFG_ENABLE	BIT(24)

/* AUDIF window (0x06402000): the ABP transmitters into the DSP */
#define MSP_AUDIF_IRQ_STATUS	0x00	/* W1C */
#define MSP_AUDIF_IRQ_MASK	0x04
#define MSP_AUDIF_ERR_STATUS	0x08	/* W1C, the SCC under/overflow bits */
#define MSP_AUDIF_ABPO_CLK(n)	(0x18 + 8 * (n))
#define MSP_AUDIF_ABPO_DATA(n)	(0x1c + 8 * (n))
#define MSP_AUDIF_ABPO_IRQ(n)	BIT(18 - (n))	/* end of frame */
#define MSP_AUDIF_ABPO_SCC(n)	BIT(14 - (n))	/* SCC error */
#define MSP_AUDIF_ABPO_ERR(n)	(0x3 << (2 * (n)))

/*
 * ABPO frame word (AudIf_i2so_activate, AudIf_i2so_NewFrameAvail): the frame
 * length in [15:0], bits 31 and 28 while running, bit 30 on the first frame.
 */
#define MSP_ABPO_WORD_LEN	0xffff
#define MSP_ABPO_WORD_RUN	(BIT(31) | BIT(28))
#define MSP_ABPO_WORD_FIRST	BIT(30)
#define MSP_ABPO_REF_HZ		324000000u	/* AudIf_i2so_setFs */

/* AUDBRG window (0x06404000): input stream n reads a ring into ABPO(n+1) */
#define MSP_BRG_ISTREAM(n)	(0x280 + 0x40 * (n))
#define MSP_BRG_START		0x00	/* ring start, A[27:4] */
#define MSP_BRG_END		0x04	/* last byte of the ring, A[27:4] */
#define MSP_BRG_STEP		0x0c	/* interrupt every STEP bytes, >> 4 */
#define MSP_BRG_CFG		0x10
#define MSP_BRG_FLUSH		0x14	/* write 1, then 0 */
#define MSP_BRG_UMACREQ		0x18	/* write 1, then 0: fetch request */
#define MSP_BRG_PTR		0x1c	/* the channel's read pointer, A[27:4] */
#define MSP_BRG_GLOBAL_IRQ_EN	0x384
#define MSP_BRG_IRQ_MASK	0x388
#define MSP_BRG_IRQ_STATUS	0x38c	/* W1C, 14 bits */
#define MSP_BRG_HIGH_ADDR	0x390	/* A[31:28] of the buffers */
#define MSP_BRG_HIGH_ADDR_IN	GENMASK(7, 4)	/* input streams, measured */
#define MSP_BRG_ISTREAM_IRQ(n)	BIT(10 + (n))
#define MSP_BRG_IRQ_ALL		0x3fff
/* channels 2 << 14, format 2 << 12, width 1 << 11, 2 bytes << 8, 8 >> 4 */
#define MSP_BRG_CFG_S16_STEREO	0xaa08
/*
 * The pool (DT memory-region, 64 KiB): the ALSA buffer, then a ring of
 * silence the channel loops over while no stream plays (see below).
 */
#define MSP_BRG_POOL		0x10000
#define MSP_BRG_SILENCE		0x1000
#define MSP_PCM_BUF_MAX		(MSP_BRG_POOL - MSP_BRG_SILENCE)
#define MSP_BRG_ALIGN		16
/*
 * Input stream 0 feeds ABPO1, the stream stock's HAL plays every system
 * sound through (TridentALSA device 0, Thal_Alsa_Audio_Open).
 */
#define MSP_PCM_ISTREAM		0
#define MSP_PCM_STALL_MS	2000
/* ABPO frame: 1024 frames (21 ms), independent of the ALSA period */
#define MSP_ABPO_FRAME		1024

/* CCU audio island regs (0x02001d48..0x02001d67, shared with main CCU) */
#define H726_CCU_AUDIO_BASE	0x02001d48
#define H726_CCU_AUDIO_SIZE	0x20
#define H726_CCU_AUDIO_CPU	0x00	/* 0xd48: 0x80000001 = 400 MHz */
#define H726_CCU_AUDIO_UMAC	0x04	/* 0xd4c: 0x82000000 */
#define H726_CCU_AUDIO_IHB	0x08	/* 0xd50: 0x81000002 = 200 MHz */
#define H726_CCU_DEMOD_BGR	0x1c	/* 0xd64: bits 23:16 + bit 7 */
#define H726_DEMOD_AUDIO_MASK	0x00ff0080

/* TVFE top reg (0x06000000): low bits cleared by DEMOD_BGR reset */
#define H726_TVFE_TOP_BASE	0x06000000
#define H726_TVFE_TOP_SIZE	0x10
#define H726_TVFE_TOP_EN	0x00007f1f

/* DSP registers (bit 15 set = 8-bit register) */
#define DSP_BOOT_MARK		0x0000
#define DSP_VERSION		0x0001
#define DSP_GLOBAL_ENABLE	0x0002
#define DSP_SPDIFRX2_CFG	0x0008
#define DSP_I2SIN1_CFG		0x0012
#define DSP_I2SIN1_PREGAIN	0x0013
#define DSP_I2SOUT1_FORMAT	0x001e
#define DSP_I2SOUT1_CFG		0x001f
#define DSP_I2SOUT1_SOURCE	0x0020
#define DSP_DELAY1_SOURCE	0x0036
#define DSP_MASTER_VOL_L	0x0050
#define DSP_MASTER_VOL_R	0x0051
#define DSP_VOLUME_L		0x0052
#define DSP_VOLUME_R		0x0053
#define DSP_PEQST2_SOURCE	0x0090
#define DSP_TONECTL_SOURCE	0x0096
#define DSP_QPEAK_L		0x00b2
#define DSP_QPEAK_R		0x00b3
#define DSP_CLOCK		0x00ee
#define DSP_FW_MINOR		0x00fc
#define DSP_DRC_INPUT_SOURCE	0x0118	/* DRC1.in0 / DRC2.in0, one byte each */
#define DSP_MIXER2_GAIN_IN0	0x0100	/* out0 gain in [15:8], out1 in [7:0] */
#define DSP_MIXER2_GAIN_IN1	0x0101
#define DSP_MIXER2_GAIN_IN2	0x0102
#define DSP_MIXER2_GAIN_IN3	0x0103
#define DSP_HDMI_MUTE		0x8017
#define DSP_HDMI_RX_ENABLE	0x8034
#define DSP_PEQST1_SOURCE_L	0x8052
#define DSP_PEQST1_SOURCE_R	0x8053
#define DSP_DRC_SOURCE_L	0x8062
#define DSP_DRC_SOURCE_R	0x8063
#define DSP_QPEAK_IN0		0x80b2
#define DSP_QPEAK_IN1		0x80b3
#define DSP_MIXER2_SOURCE_IN0	0x8100	/* MIXER2.in0..in3, 8-bit each */
#define DSP_MIXER2_SOURCE_IN1	0x8101
#define DSP_MIXER2_SOURCE_IN2	0x8102
#define DSP_MIXER2_SOURCE_IN3	0x8103
#define DSP_PATCH_FLAG		0x80ff
#define DSP_DOWNLOAD_RESET	0xfff7

/* DSP source ports */
#define DSP_PORT_I2SIN1_OUT0	0x16
#define DSP_PORT_I2SIN1_OUT1	0x17
/*
 * The decoder that ABPO1 feeds. H713 numbering puts DECODER3 at 0x4a/0x4b;
 * on the H726 firmware the stream shows up at 0x3a (left) / 0x3b (right),
 * measured with QPEAK and a stereo tone of unequal levels (2026-12-04).
 */
#define DSP_PORT_DECODER3_OUT0	0x3a
#define DSP_PORT_DECODER3_OUT1	0x3b
#define DSP_PORT_MIXER2_OUT0	0x7c
#define DSP_PORT_MIXER2_OUT1	0x7d
/* MAPI_AUD_SetMixer(.., 32): the gain stock's preset gives every input */
#define DSP_MIXER2_GAIN		0x20

#define DSP_CLOCK_MASK		0x7f80
#define DSP_CLOCK_STEP3		0x0180
#define DSP_ALIVE_ANSWER	0x0180
#define DSP_PATCH_FLAG_OK	0x0001
#define DSP_VERSION_OK		0x0c19

#define MSP_VOL_MAX		400
#define MSP_VOL_MASK		0xffc0
#define MSP_VOL_SHIFT		6
#define MSP_VOL_BITS		10
#define MSP_MUTE_VALUE		0x8000

static const DECLARE_TLV_DB_SCALE(msp_volume_tlv, -10000, 25, 0);

struct h726_msp {
	struct device *dev;
	struct mutex lock;
	void __iomem *mbox;
	void __iomem *top;
	void __iomem *audif;
	void __iomem *ccu_audio;
	void __iomem *tvfe_top;

	const u8 *fw;
	size_t fw_size;

	struct snd_card *card;
	struct dentry *debugfs;

	bool running;
	bool input_on;
	bool muted;
	long volume;

	/*
	 * The playback PCM through the audio bridge; brg is NULL without the
	 * "audbrg" window in the DT. pcm_lock guards pcm_sub, pcm_running and
	 * tx_on between the PCM callbacks and the two interrupt handlers.
	 */
	void __iomem *brg;
	int irq_brg;			/* SPI 115, the ring's STEP interrupt */
	int irq_audif;			/* SPI 113, the ABPO frame interrupt */
	bool irqs_live;			/* off while the island is down */
	struct snd_pcm *pcm;
	spinlock_t pcm_lock;
	struct snd_pcm_substream *pcm_sub;
	bool pcm_running;
	bool tx_on;			/* the ABPO runs (on the silence ring when idle) */
	void *pool;
	dma_addr_t pool_dma;
	struct snd_dma_buffer pcm_dmab;	/* the pool minus the silence ring */
	dma_addr_t ring_dma;
	size_t ring_bytes;
	size_t period_bytes;
	struct timer_list stall_timer;
	u32 stall_ptr;
	unsigned int frames_sent;
	unsigned int brg_irqs;
	unsigned int abpo_errors;
	unsigned int stalls;
};

static void msp_pcm_island_lost(struct h726_msp *msp);
static void msp_pcm_island_ready(struct h726_msp *msp);

static u16 msp_volume_to_reg(long ctl)
{
	s32 qdb = clamp_t(long, ctl, 0, MSP_VOL_MAX) - MSP_VOL_MAX;

	return ((u16)qdb & GENMASK(MSP_VOL_BITS - 1, 0)) << MSP_VOL_SHIFT;
}

static int msp_wait_status(struct h726_msp *msp, u32 mask, bool want_set)
{
	ktime_t deadline = ktime_add_ms(ktime_get(), 50);

	while (ktime_before(ktime_get(), deadline)) {
		if (!!(readl(msp->mbox + MSP_MB_STATUS) & mask) == want_set)
			return 0;
		cpu_relax();
	}

	return -ETIMEDOUT;
}

static int msp_dsp_write(struct h726_msp *msp, u16 addr, u16 val)
{
	int ret = msp_wait_status(msp, MSP_ST_DSP1_WBUSY, false);

	if (ret)
		return ret;

	writel(((u32)addr << 16) | val, msp->mbox + MSP_MB_DSP1_WRITE);
	return 0;
}

static int msp_dsp_read(struct h726_msp *msp, u16 addr, u16 *out,
			bool downloading)
{
	ktime_t issued, deadline;
	bool pending_seen = false;
	int reissues = 0;
	int ret;

	ret = msp_wait_status(msp, MSP_ST_DSP1_WBUSY, false);
	if (ret)
		return ret;

	writel((u32)addr << 16, msp->mbox + MSP_MB_DSP1_READ);
	issued = ktime_get();
	deadline = ktime_add_ms(issued, 100);

	while (ktime_before(ktime_get(), deadline)) {
		u32 data = readl(msp->mbox + MSP_MB_DSP1_READ);
		u32 st = readl(msp->mbox + MSP_MB_STATUS);

		if ((data & MSP_DATA_PENDING) || !(st & MSP_ST_DSP1_RREADY)) {
			pending_seen = true;
		} else if (pending_seen ||
			   (downloading &&
			    ktime_us_delta(ktime_get(), issued) > 500)) {
			*out = data & MSP_DATA_VALUE;
			return 0;
		} else if (!downloading && reissues < 40 &&
			   ktime_us_delta(ktime_get(), issued) > 50) {
			writel((u32)addr << 16, msp->mbox + MSP_MB_DSP1_READ);
			issued = ktime_get();
			reissues++;
		}
		cpu_relax();
	}

	return -ETIMEDOUT;
}

static int msp_dsp_update(struct h726_msp *msp, u16 addr, u16 mask, u16 val)
{
	u16 old;
	int ret;

	if (mask == 0xffff)
		return msp_dsp_write(msp, addr, val);

	ret = msp_dsp_read(msp, addr, &old, false);
	if (ret)
		return ret;

	return msp_dsp_write(msp, addr, (old & ~mask) | (val & mask));
}

static int msp_kick_block(struct h726_msp *msp, int block)
{
	ktime_t deadline = ktime_add_ms(ktime_get(), 500);
	u16 val = 0;

	while (ktime_before(ktime_get(), deadline)) {
		int ret = msp_dsp_read(msp, DSP_CLOCK, &val, true);

		if (ret)
			return ret;
		if (val == DSP_ALIVE_ANSWER)
			return 0;
		usleep_range(100, 200);
	}

	dev_warn(msp->dev, "block %d kick: 0x00ee=%#06x\n", block, val);
	return 0;
}

static int msp_apply_controls(struct h726_msp *msp)
{
	u16 vol = msp_volume_to_reg(msp->volume);
	u16 mute = msp->muted ? MSP_MUTE_VALUE : 0;
	int ret;

	ret = msp_dsp_update(msp, DSP_I2SIN1_CFG, BIT(15),
			     msp->input_on ? BIT(15) : 0);
	if (ret)
		return ret;

	ret = msp_dsp_update(msp, DSP_VOLUME_L, MSP_VOL_MASK, vol);
	if (ret)
		return ret;
	ret = msp_dsp_update(msp, DSP_VOLUME_R, MSP_VOL_MASK, vol);
	if (ret)
		return ret;

	ret = msp_dsp_update(msp, DSP_MASTER_VOL_L, MSP_VOL_MASK, mute);
	if (ret)
		return ret;
	return msp_dsp_update(msp, DSP_MASTER_VOL_R, MSP_VOL_MASK, mute);
}

struct msp_graph_step {
	u16 addr, mask, val;
};

static const struct msp_graph_step msp_graph_head[] = {
	{ DSP_GLOBAL_ENABLE,   0x8000, 0x8000 },
	{ DSP_HDMI_RX_ENABLE,  0x0090, 0x0010 },
	{ DSP_I2SIN1_CFG,      0xa3ff, 0x8180 },
	{ DSP_I2SIN1_PREGAIN,  0xff00, 0x2000 },
};

/* Path 0xC1 "HDMI2PCM_TO_SPEAKER": I2SIN1 straight into DRC1/DRC2. */
static const struct msp_graph_step msp_graph_hdmi_only[] = {
	{ DSP_DRC_INPUT_SOURCE, 0xffff, 0x1617 },
};

/*
 * Path 0x89 with HDMI on MIXER2.in2/in3 directly (stock puts SURRDEC and
 * SURRPOSTPRO in front; left out so HDMI keeps the processing it had under
 * path 0xC1) and DECODER3, the DSP's end of the bridge PCM, on in0/in1.
 */
static const struct msp_graph_step msp_graph_mixed[] = {
	{ DSP_MIXER2_SOURCE_IN2, 0x00ff, DSP_PORT_I2SIN1_OUT0 },
	{ DSP_MIXER2_SOURCE_IN3, 0x00ff, DSP_PORT_I2SIN1_OUT1 },
	{ DSP_MIXER2_SOURCE_IN0, 0x00ff, DSP_PORT_DECODER3_OUT0 },
	{ DSP_MIXER2_SOURCE_IN1, 0x00ff, DSP_PORT_DECODER3_OUT1 },
	{ DSP_MIXER2_GAIN_IN0,   0xff00, DSP_MIXER2_GAIN << 8 },
	{ DSP_MIXER2_GAIN_IN2,   0xff00, DSP_MIXER2_GAIN << 8 },
	{ DSP_MIXER2_GAIN_IN1,   0x00ff, DSP_MIXER2_GAIN },
	{ DSP_MIXER2_GAIN_IN3,   0x00ff, DSP_MIXER2_GAIN },
	{ DSP_DRC_INPUT_SOURCE,  0xffff, (DSP_PORT_MIXER2_OUT0 << 8) |
					 DSP_PORT_MIXER2_OUT1 },
};

/* DRC1/DRC2 -> TONECONTROL1 -> PEQST2 -> PEQST1 -> VOLUME1/2 -> I2SOUT1 */
static const struct msp_graph_step msp_graph_tail[] = {
	{ DSP_DRC_SOURCE_L,    0x00ff, 0x0092 },
	{ DSP_DRC_SOURCE_R,    0x00ff, 0x0093 },
	{ DSP_TONECTL_SOURCE,  0xffff, 0x7273 },
	{ DSP_PEQST2_SOURCE,   0xffff, 0x9a9b },
	{ DSP_PEQST1_SOURCE_L, 0x00ff, 0x0098 },
	{ DSP_PEQST1_SOURCE_R, 0x00ff, 0x0099 },
	{ DSP_DELAY1_SOURCE,   0xffff, 0x6263 },
	{ DSP_I2SOUT1_SOURCE,  0xffff, 0x6263 },
	{ DSP_VOLUME_L,        0xffc0, 0x0000 },
	{ DSP_VOLUME_R,        0xffc0, 0x0000 },
	{ DSP_MASTER_VOL_L,    0xffc0, 0x0000 },
	{ DSP_MASTER_VOL_R,    0xffc0, 0x0000 },
	{ DSP_I2SOUT1_FORMAT,  0xffff, 0xa440 },
	{ DSP_I2SOUT1_CFG,     0xf93f, 0x3000 },
	{ DSP_HDMI_MUTE,       0x0001, 0x0000 },
	{ DSP_SPDIFRX2_CFG,    0x8000, 0x8000 },
};

static int msp_graph_steps(struct h726_msp *msp,
			   const struct msp_graph_step *steps, size_t n)
{
	size_t i;
	int ret;

	for (i = 0; i < n; i++) {
		ret = msp_dsp_update(msp, steps[i].addr, steps[i].mask,
				     steps[i].val);
		if (ret)
			return ret;
	}
	return 0;
}

static int msp_build_graph(struct h726_msp *msp)
{
	int ret;

	ret = msp_graph_steps(msp, msp_graph_head, ARRAY_SIZE(msp_graph_head));
	if (ret)
		return ret;
	if (msp->brg)
		ret = msp_graph_steps(msp, msp_graph_mixed,
				      ARRAY_SIZE(msp_graph_mixed));
	else
		ret = msp_graph_steps(msp, msp_graph_hdmi_only,
				      ARRAY_SIZE(msp_graph_hdmi_only));
	if (ret)
		return ret;
	return msp_graph_steps(msp, msp_graph_tail, ARRAY_SIZE(msp_graph_tail));
}

static int msp_bringup(struct h726_msp *msp)
{
	u8 qpeak_l, qpeak_r;
	u32 bgr, tvfe, cfg;
	u16 flag = 0, ver = 0, minor = 0, scratch = 0;
	size_t i, pairs = msp->fw_size / 4;
	int block = -1, ret;

	msp->running = false;
	msp_pcm_island_lost(msp);

	/* Enable H726 audio island clocks at stock rates */
	writel(0x80000001, msp->ccu_audio + H726_CCU_AUDIO_CPU);
	writel(0x82000000, msp->ccu_audio + H726_CCU_AUDIO_UMAC);
	writel(0x81000002, msp->ccu_audio + H726_CCU_AUDIO_IHB);

	/* Reset audio island and restore TVFE top routing bits */
	tvfe = readl(msp->tvfe_top);
	bgr = readl(msp->ccu_audio + H726_CCU_DEMOD_BGR);
	writel(bgr & ~H726_DEMOD_AUDIO_MASK, msp->ccu_audio + H726_CCU_DEMOD_BGR);
	usleep_range(10000, 12000);
	writel(bgr | H726_DEMOD_AUDIO_MASK, msp->ccu_audio + H726_CCU_DEMOD_BGR);
	usleep_range(20000, 22000);
	writel(tvfe | H726_TVFE_TOP_EN, msp->tvfe_top);

	/* Audio top clock dividers and enable */
	writel(readl(msp->top + MSP_TOP_CTL) | MSP_TOP_CTL_CLK,
	       msp->top + MSP_TOP_CTL);
	cfg = (readl(msp->top + MSP_TOP_CFG) & MSP_TOP_CFG_KEEP) |
	      MSP_TOP_CFG_DIVIDERS;
	writel(cfg, msp->top + MSP_TOP_CFG);
	writel(cfg | MSP_TOP_CFG_ENABLE, msp->top + MSP_TOP_CFG);
	msleep(350);

	/* Enter download mode and stream MSPM patch blocks */
	ret = msp_dsp_update(msp, DSP_CLOCK, DSP_CLOCK_MASK, DSP_CLOCK_STEP3);
	if (ret)
		return ret;
	ret = msp_dsp_write(msp, DSP_DOWNLOAD_RESET, 0);
	if (ret)
		return ret;
	ret = msp_dsp_write(msp, DSP_BOOT_MARK, 0);
	if (ret)
		return ret;
	msleep(200);

	for (i = 0; i < pairs; i++) {
		u16 addr = get_unaligned_be16(msp->fw + 4 * i);
		u16 val = get_unaligned_be16(msp->fw + 4 * i + 2);

		if (addr == MSP_FW_MAGIC_ADDR && val == MSP_FW_MAGIC_VAL) {
			if (block >= 0) {
				ret = msp_kick_block(msp, block);
				if (ret)
					return ret;
			}
			block++;
		}
		ret = msp_dsp_write(msp, addr, val);
		if (ret)
			return ret;
	}
	ret = msp_kick_block(msp, block);
	if (ret)
		return ret;
	msleep(300);

	ret = msp_dsp_read(msp, DSP_PATCH_FLAG, &flag, false);
	if (ret)
		return ret;
	ret = msp_dsp_read(msp, DSP_VERSION, &ver, false);
	if (ret)
		return ret;
	msp_dsp_read(msp, DSP_FW_MINOR, &minor, false);
	if (flag != DSP_PATCH_FLAG_OK || ver != DSP_VERSION_OK) {
		dev_err(msp->dev, "patch verify failed: flag=%#06x ver=%#06x\n",
			flag, ver);
		return -EIO;
	}

	writel(MSP_ROUTE_ON, msp->mbox + MSP_MB_ROUTE);
	msleep(20);

	ret = msp_build_graph(msp);
	if (ret)
		return ret;

	/*
	 * QPEAK for the debugfs level: the mixer output when there is one
	 * (HDMI and the PCM), else I2SIN1 (HDMI).
	 */
	qpeak_l = msp->brg ? DSP_PORT_MIXER2_OUT0 : DSP_PORT_I2SIN1_OUT0;
	qpeak_r = msp->brg ? DSP_PORT_MIXER2_OUT1 : DSP_PORT_I2SIN1_OUT1;
	msp_dsp_write(msp, DSP_QPEAK_IN0, qpeak_l);
	msp_dsp_read(msp, DSP_CLOCK, &scratch, false);
	msp_dsp_write(msp, DSP_QPEAK_IN1, qpeak_r);
	msp_dsp_read(msp, DSP_CLOCK, &scratch, false);

	ret = msp_apply_controls(msp);
	if (ret)
		return ret;

	msp_pcm_island_ready(msp);
	msp->running = true;
	dev_info(msp->dev, "DSP online: ver=%#06x minor=%#06x (%zu pairs, %d blocks)\n",
		 ver, minor, pairs, block + 1);
	return 0;
}

/* ---- the bridge PCM ----------------------------------------------------- */

/*
 * The ring in DRAM is read by the AUDBRG input stream (the "read line
 * buffer") and handed to the AUDIF transmitter ABPO(n+1), which sends it into
 * the DSP's DECODER3. Taken over from the vendor module:
 *
 *  - The channel has no enable bit. It fetches once START/END/STEP/CFG stand,
 *    the flush has been pulsed and UMACREQ kicked (audbrg_istream_config,
 *    alsa_audbrg_istream_start), and interrupts every STEP bytes. STEP is one
 *    ALSA period, so that is the period interrupt; the ALSA pointer is the
 *    channel's own read pointer.
 *  - START/END/PTR hold A[27:4]; A[31:28] of the input streams is bits
 *    [7:4] of AUDBRG+0x390 (measured: with only [3:0] set, the channel
 *    fetches from elsewhere and the DSP gets garbage). Stock writes 0 there,
 *    since its IOMMU hands out addresses below 256 MiB; here master 6 stays
 *    in IOMMU bypass, the ring comes from the "memory-region" pool and the
 *    nibble keeps its physical value.
 *  - The ABPO is fed frame by frame: its DATA register (ISTREAM1_CONFIG in
 *    the vendor's register list: count [15:0], nchans [19:16], 0 = stereo)
 *    takes a word naming the frame length, and at the end of each frame it
 *    interrupts and wants the next word (AudIf_i2so_Interrupt). Its CLK
 *    register (ISTREAM1_SAMREQ) is the frame rate.
 *
 * Unlike stock, the ABPO is not stopped between streams. Measured on the
 * device with a stereo tone of unequal levels: the first stream after a DSP
 * reset always arrives in order (left on DECODER3.out0), but every later
 * stop and start of the ABPO left the channels swapped about one time in
 * three - the DSP's end keeps a word phase that only an island reset clears.
 * Restarting only the AUDBRG channel under a running ABPO never moved it. So
 * the ABPO starts once, right after the DSP comes up, and runs until the
 * island goes down; without a stream the channel loops over a small ring of
 * zeros behind the ALSA buffer, and START/STOP only re-point the channel.
 *
 * Nothing in the bridge or the AUDIF may be touched while the island is down
 * (an unclocked access hangs the bus): both interrupt lines are off around
 * every island reset, and a running stream is stopped first.
 */

static const struct snd_pcm_hardware msp_pcm_hw = {
	.info			= SNDRV_PCM_INFO_MMAP |
				  SNDRV_PCM_INFO_MMAP_VALID |
				  SNDRV_PCM_INFO_INTERLEAVED |
				  SNDRV_PCM_INFO_BLOCK_TRANSFER,
	.formats		= SNDRV_PCM_FMTBIT_S16_LE,
	.rates			= SNDRV_PCM_RATE_48000,
	.rate_min		= 48000,
	.rate_max		= 48000,
	.channels_min		= 2,
	.channels_max		= 2,
	.buffer_bytes_max	= MSP_PCM_BUF_MAX,
	.period_bytes_min	= 256,
	.period_bytes_max	= MSP_PCM_BUF_MAX / 2,
	.periods_min		= 2,
	.periods_max		= 64,
};

static void msp_brg_pulse(struct h726_msp *msp, unsigned int reg)
{
	writel(1, msp->brg + reg);
	writel(0, msp->brg + reg);
}

/*
 * Point the input stream at a ring and restart its fetch: flush, then the
 * request (audbrg_istream_config + alsa_audbrg_istream_start). The ABPO keeps
 * running across this. Both rings sit in the pool, so the high nibble stays.
 */
static void msp_brg_ring(struct h726_msp *msp, dma_addr_t dma, size_t bytes,
			 size_t step)
{
	void __iomem *ch = msp->brg + MSP_BRG_ISTREAM(MSP_PCM_ISTREAM);

	writel(0, ch + MSP_BRG_UMACREQ);
	writel((lower_32_bits(dma) >> 4) & 0xffffff, ch + MSP_BRG_START);
	writel((lower_32_bits(dma + bytes - 1) >> 4) & 0xffffff,
	       ch + MSP_BRG_END);
	writel(step >> 4, ch + MSP_BRG_STEP);
	writel(MSP_BRG_CFG_S16_STEREO, ch + MSP_BRG_CFG);
	msp_brg_pulse(msp, MSP_BRG_ISTREAM(MSP_PCM_ISTREAM) + MSP_BRG_FLUSH);
	msp_brg_pulse(msp, MSP_BRG_ISTREAM(MSP_PCM_ISTREAM) + MSP_BRG_UMACREQ);
}

static void msp_brg_silence(struct h726_msp *msp)
{
	msp_brg_ring(msp, msp->pool_dma + MSP_PCM_BUF_MAX, MSP_BRG_SILENCE,
		     MSP_BRG_SILENCE);
}

/* With msp->lock held and the island up: start the ABPO for good. */
static void msp_tx_start(struct h726_msp *msp)
{
	const unsigned int n = MSP_PCM_ISTREAM;
	const u32 word = MSP_ABPO_WORD_RUN | MSP_ABPO_FRAME;
	unsigned long flags;
	u32 div, v;

	v = readl(msp->brg + MSP_BRG_HIGH_ADDR) & ~MSP_BRG_HIGH_ADDR_IN;
	writel(v | FIELD_PREP(MSP_BRG_HIGH_ADDR_IN,
			      lower_32_bits(msp->pool_dma) >> 28),
	       msp->brg + MSP_BRG_HIGH_ADDR);
	msp_brg_silence(msp);

	/* the channel interrupt stays masked until a stream starts */
	writel(MSP_BRG_ISTREAM_IRQ(n), msp->brg + MSP_BRG_IRQ_STATUS);
	v = readl(msp->brg + MSP_BRG_GLOBAL_IRQ_EN);
	writel(v | BIT(0), msp->brg + MSP_BRG_GLOBAL_IRQ_EN);

	/* AudIf_i2so_Open: acknowledge, clear the SCC errors, unmask */
	writel(MSP_AUDIF_ABPO_IRQ(n), msp->audif + MSP_AUDIF_IRQ_STATUS);
	writel(MSP_AUDIF_ABPO_ERR(n), msp->audif + MSP_AUDIF_ERR_STATUS);
	v = readl(msp->audif + MSP_AUDIF_IRQ_MASK);
	writel(v | MSP_AUDIF_ABPO_IRQ(n), msp->audif + MSP_AUDIF_IRQ_MASK);

	spin_lock_irqsave(&msp->pcm_lock, flags);
	msp->tx_on = true;
	spin_unlock_irqrestore(&msp->pcm_lock, flags);

	/*
	 * AudIf_i2so_activate: the first frame word, the clock (324 MHz / Fs
	 * in 8.8 fixed point, shifted up by eight), then the next frame word
	 * primed as the vendor's write path does.
	 */
	div = (MSP_ABPO_REF_HZ / 48000) << 8;
	div += ((((MSP_ABPO_REF_HZ % 48000) << 9) / 48000) + 1) >> 1;
	writel(word | MSP_ABPO_WORD_FIRST, msp->audif + MSP_AUDIF_ABPO_DATA(n));
	writel(div << 8, msp->audif + MSP_AUDIF_ABPO_CLK(n));
	writel(word, msp->audif + MSP_AUDIF_ABPO_DATA(n));
}

/* With msp->lock held, the island still up: AudIf_i2so_Close, stream stop. */
static void msp_tx_stop(struct h726_msp *msp)
{
	const unsigned int n = MSP_PCM_ISTREAM;
	unsigned long flags;
	u32 v;

	spin_lock_irqsave(&msp->pcm_lock, flags);
	if (!msp->tx_on) {
		spin_unlock_irqrestore(&msp->pcm_lock, flags);
		return;
	}
	msp->tx_on = false;
	spin_unlock_irqrestore(&msp->pcm_lock, flags);

	writel(0, msp->audif + MSP_AUDIF_ABPO_CLK(n));
	writel(MSP_ABPO_WORD_RUN & ~BIT(31), msp->audif + MSP_AUDIF_ABPO_DATA(n));
	v = readl(msp->audif + MSP_AUDIF_IRQ_MASK);
	writel(v & ~MSP_AUDIF_ABPO_IRQ(n), msp->audif + MSP_AUDIF_IRQ_MASK);

	writel(0, msp->brg + MSP_BRG_ISTREAM(n) + MSP_BRG_UMACREQ);
	msp_brg_pulse(msp, MSP_BRG_ISTREAM(n) + MSP_BRG_FLUSH);
	v = readl(msp->brg + MSP_BRG_IRQ_MASK);
	writel(v & ~MSP_BRG_ISTREAM_IRQ(n), msp->brg + MSP_BRG_IRQ_MASK);
}

/* the substream to wake, or NULL; under pcm_lock so a closing stream is safe */
static struct snd_pcm_substream *msp_pcm_active(struct h726_msp *msp)
{
	struct snd_pcm_substream *sub = NULL;
	unsigned long flags;

	spin_lock_irqsave(&msp->pcm_lock, flags);
	if (msp->pcm_running)
		sub = msp->pcm_sub;
	spin_unlock_irqrestore(&msp->pcm_lock, flags);

	return sub;
}

/* SPI 115: the input stream has read another STEP of the ring */
static irqreturn_t msp_brg_irq(int irq, void *data)
{
	struct h726_msp *msp = data;
	struct snd_pcm_substream *sub;
	u32 status;

	status = readl(msp->brg + MSP_BRG_IRQ_STATUS) & MSP_BRG_IRQ_ALL;
	if (!status)
		return IRQ_NONE;
	writel(status, msp->brg + MSP_BRG_IRQ_STATUS);
	msp->brg_irqs++;

	if (status & MSP_BRG_ISTREAM_IRQ(MSP_PCM_ISTREAM)) {
		sub = msp_pcm_active(msp);
		if (sub)
			snd_pcm_period_elapsed(sub);
	}

	return IRQ_HANDLED;
}

/*
 * SPI 113: the ABPO has sent a frame. Everything pending is acknowledged, as
 * the vendor's Handle_AudIf_ISR_interrupt does: the line is level triggered.
 */
static irqreturn_t msp_audif_irq(int irq, void *data)
{
	struct h726_msp *msp = data;
	const unsigned int n = MSP_PCM_ISTREAM;
	unsigned long flags;
	u32 status, err;

	status = readl(msp->audif + MSP_AUDIF_IRQ_STATUS);
	if (!status)
		return IRQ_NONE;
	writel(status, msp->audif + MSP_AUDIF_IRQ_STATUS);

	if (status & MSP_AUDIF_ABPO_IRQ(n)) {
		spin_lock_irqsave(&msp->pcm_lock, flags);
		if (msp->tx_on) {
			writel(MSP_ABPO_WORD_RUN | MSP_ABPO_FRAME,
			       msp->audif + MSP_AUDIF_ABPO_DATA(n));
			msp->frames_sent++;
		}
		spin_unlock_irqrestore(&msp->pcm_lock, flags);
	}

	/* SCC errors are not unmasked; seen when the frame interrupt fires */
	if (status & MSP_AUDIF_ABPO_SCC(n)) {
		err = readl(msp->audif + MSP_AUDIF_ERR_STATUS);
		writel(err & MSP_AUDIF_ABPO_ERR(n),
		       msp->audif + MSP_AUDIF_ERR_STATUS);
		msp->abpo_errors++;
		dev_warn_ratelimited(msp->dev,
				     "ABPO%u SCC %s (err %#010x, %u so far)\n",
				     n + 1, err & (0x2 << (2 * n)) ?
				     "overflow" : "underflow",
				     err, msp->abpo_errors);
	}

	return IRQ_HANDLED;
}

static u32 msp_pcm_hw_ptr(struct h726_msp *msp)
{
	void __iomem *ch = msp->brg + MSP_BRG_ISTREAM(MSP_PCM_ISTREAM);
	u32 addr;

	addr = FIELD_GET(MSP_BRG_HIGH_ADDR_IN,
			 readl(msp->brg + MSP_BRG_HIGH_ADDR)) << 28;
	addr |= (readl(ch + MSP_BRG_PTR) & 0xffffff) << 4;

	return addr - lower_32_bits(msp->ring_dma);
}

/*
 * A channel that stopped reading would leave the player waiting for ever.
 * Two seconds without movement of the read pointer is an xrun, logged with
 * the state that tells the failure modes apart.
 */
static void msp_pcm_stall_timer(struct timer_list *t)
{
	struct h726_msp *msp = timer_container_of(msp, t, stall_timer);
	struct snd_pcm_substream *sub = msp_pcm_active(msp);
	u32 ptr;

	if (!sub)
		return;
	ptr = msp_pcm_hw_ptr(msp);
	if (ptr != msp->stall_ptr) {
		msp->stall_ptr = ptr;
		mod_timer(&msp->stall_timer,
			  jiffies + msecs_to_jiffies(MSP_PCM_STALL_MS));
		return;
	}
	msp->stalls++;
	dev_warn(msp->dev,
		 "PCM stalled: read pointer %#x unchanged for %u ms, %u frames sent, AUDIF err %#010x, AUDBRG status %#010x\n",
		 ptr, MSP_PCM_STALL_MS, msp->frames_sent,
		 readl(msp->audif + MSP_AUDIF_ERR_STATUS),
		 readl(msp->brg + MSP_BRG_IRQ_STATUS));
	snd_pcm_stop_xrun(sub);
}

static int msp_pcm_open(struct snd_pcm_substream *substream)
{
	struct h726_msp *msp = snd_pcm_substream_chip(substream);
	struct snd_pcm_runtime *runtime = substream->runtime;
	unsigned long flags;
	bool running;
	int ret;

	mutex_lock(&msp->lock);
	running = msp->running;
	mutex_unlock(&msp->lock);
	if (!running)
		return -ENXIO;

	runtime->hw = msp_pcm_hw;
	/* STEP and START/END count in 16-byte units; the ring holds whole periods */
	ret = snd_pcm_hw_constraint_step(runtime, 0,
					 SNDRV_PCM_HW_PARAM_PERIOD_BYTES,
					 MSP_BRG_ALIGN);
	if (ret < 0)
		return ret;
	ret = snd_pcm_hw_constraint_integer(runtime, SNDRV_PCM_HW_PARAM_PERIODS);
	if (ret < 0)
		return ret;

	spin_lock_irqsave(&msp->pcm_lock, flags);
	msp->pcm_sub = substream;
	msp->pcm_running = false;
	spin_unlock_irqrestore(&msp->pcm_lock, flags);

	return 0;
}

static int msp_pcm_close(struct snd_pcm_substream *substream)
{
	struct h726_msp *msp = snd_pcm_substream_chip(substream);
	unsigned long flags;

	timer_delete_sync(&msp->stall_timer);
	spin_lock_irqsave(&msp->pcm_lock, flags);
	msp->pcm_running = false;
	msp->pcm_sub = NULL;
	spin_unlock_irqrestore(&msp->pcm_lock, flags);

	return 0;
}

/* the ALSA buffer is the front of the pool, whatever size was asked for */
static int msp_pcm_hw_params(struct snd_pcm_substream *substream,
			     struct snd_pcm_hw_params *params)
{
	struct h726_msp *msp = snd_pcm_substream_chip(substream);

	snd_pcm_set_runtime_buffer(substream, &msp->pcm_dmab);
	return 0;
}

static int msp_pcm_hw_free(struct snd_pcm_substream *substream)
{
	snd_pcm_set_runtime_buffer(substream, NULL);
	return 0;
}

static int msp_pcm_prepare(struct snd_pcm_substream *substream)
{
	struct h726_msp *msp = snd_pcm_substream_chip(substream);
	size_t bytes = snd_pcm_lib_buffer_bytes(substream);
	size_t period = snd_pcm_lib_period_bytes(substream);

	if (!READ_ONCE(msp->running))
		return -ENXIO;
	if ((bytes | period) & (MSP_BRG_ALIGN - 1))
		return -EINVAL;

	msp->ring_dma = substream->runtime->dma_addr;
	msp->ring_bytes = bytes;
	msp->period_bytes = period;
	return 0;
}

static int msp_pcm_trigger(struct snd_pcm_substream *substream, int cmd)
{
	struct h726_msp *msp = snd_pcm_substream_chip(substream);
	const unsigned int n = MSP_PCM_ISTREAM;
	unsigned long flags;
	u32 v;

	switch (cmd) {
	case SNDRV_PCM_TRIGGER_START:
		if (!READ_ONCE(msp->irqs_live) || !READ_ONCE(msp->tx_on))
			return -EIO;

		/* from the silence ring onto the ALSA buffer, period IRQ on */
		msp_brg_ring(msp, msp->ring_dma, msp->ring_bytes,
			     msp->period_bytes);
		writel(MSP_BRG_ISTREAM_IRQ(n), msp->brg + MSP_BRG_IRQ_STATUS);
		v = readl(msp->brg + MSP_BRG_IRQ_MASK);
		writel(v | MSP_BRG_ISTREAM_IRQ(n), msp->brg + MSP_BRG_IRQ_MASK);

		spin_lock_irqsave(&msp->pcm_lock, flags);
		msp->pcm_running = true;
		spin_unlock_irqrestore(&msp->pcm_lock, flags);

		msp->stall_ptr = msp_pcm_hw_ptr(msp);
		mod_timer(&msp->stall_timer,
			  jiffies + msecs_to_jiffies(MSP_PCM_STALL_MS));
		return 0;

	case SNDRV_PCM_TRIGGER_STOP:
		spin_lock_irqsave(&msp->pcm_lock, flags);
		msp->pcm_running = false;
		spin_unlock_irqrestore(&msp->pcm_lock, flags);
		/* not _sync: STOP may come from the timer's own xrun */
		timer_delete(&msp->stall_timer);
		if (!READ_ONCE(msp->irqs_live) || !READ_ONCE(msp->tx_on))
			return 0;	/* the island went down under us */

		/* back onto the silence ring; the ABPO keeps running */
		v = readl(msp->brg + MSP_BRG_IRQ_MASK);
		writel(v & ~MSP_BRG_ISTREAM_IRQ(n), msp->brg + MSP_BRG_IRQ_MASK);
		msp_brg_silence(msp);
		return 0;

	default:
		return -EINVAL;
	}
}

static snd_pcm_uframes_t msp_pcm_pointer(struct snd_pcm_substream *substream)
{
	struct h726_msp *msp = snd_pcm_substream_chip(substream);
	u32 off = msp_pcm_hw_ptr(msp);

	/* still on the silence ring right after START */
	if (off >= msp->ring_bytes)
		off = 0;

	return bytes_to_frames(substream->runtime, off);
}

static const struct snd_pcm_ops msp_pcm_ops = {
	.open		= msp_pcm_open,
	.close		= msp_pcm_close,
	.hw_params	= msp_pcm_hw_params,
	.hw_free	= msp_pcm_hw_free,
	.prepare	= msp_pcm_prepare,
	.trigger	= msp_pcm_trigger,
	.pointer	= msp_pcm_pointer,
};

/* With msp->lock held, before the island goes down. */
static void msp_pcm_island_lost(struct h726_msp *msp)
{
	struct snd_pcm_substream *sub;
	unsigned long flags;

	if (!msp->brg)
		return;

	spin_lock_irqsave(&msp->pcm_lock, flags);
	sub = msp->pcm_running ? msp->pcm_sub : NULL;
	spin_unlock_irqrestore(&msp->pcm_lock, flags);
	if (sub) {
		dev_warn(msp->dev, "PCM stopped: the audio island is being reset\n");
		snd_pcm_stop_xrun(sub);
	}

	/* tx_on implies the island is still clocked */
	msp_tx_stop(msp);
	if (msp->irqs_live) {
		disable_irq(msp->irq_brg);
		disable_irq(msp->irq_audif);
		WRITE_ONCE(msp->irqs_live, false);
	}
	timer_delete_sync(&msp->stall_timer);
}

/* With msp->lock held, once the island is up: quiet both blocks, listen. */
static void msp_pcm_island_ready(struct h726_msp *msp)
{
	if (!msp->brg)
		return;
	writel(0, msp->brg + MSP_BRG_GLOBAL_IRQ_EN);
	writel(0, msp->brg + MSP_BRG_IRQ_MASK);
	writel(MSP_BRG_IRQ_ALL, msp->brg + MSP_BRG_IRQ_STATUS);
	writel(0, msp->audif + MSP_AUDIF_IRQ_MASK);
	writel(readl(msp->audif + MSP_AUDIF_IRQ_STATUS),
	       msp->audif + MSP_AUDIF_IRQ_STATUS);
	if (!msp->irqs_live) {
		enable_irq(msp->irq_brg);
		enable_irq(msp->irq_audif);
		WRITE_ONCE(msp->irqs_live, true);
	}
	msp_tx_start(msp);
}

static void msp_release_ring(void *data)
{
	of_reserved_mem_device_release(data);
}

/* The optional bridge: window, both interrupts and the ring's memory pool. */
static int msp_pcm_probe(struct h726_msp *msp, struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	void __iomem *base;
	dma_addr_t dma;
	int ret;

	spin_lock_init(&msp->pcm_lock);
	timer_setup(&msp->stall_timer, msp_pcm_stall_timer, 0);

	if (platform_get_resource_byname(pdev, IORESOURCE_MEM, "audbrg") == NULL) {
		dev_info(dev, "no \"audbrg\" window in the device tree: no PCM\n");
		return 0;
	}
	base = devm_platform_ioremap_resource_byname(pdev, "audbrg");
	if (IS_ERR(base))
		return PTR_ERR(base);
	msp->irq_brg = platform_get_irq_byname(pdev, "audbrg");
	if (msp->irq_brg < 0)
		return msp->irq_brg;
	msp->irq_audif = platform_get_irq_byname(pdev, "audif");
	if (msp->irq_audif < 0)
		return msp->irq_audif;

	/* the ring has to sit where the bridge reaches it, see above */
	ret = of_reserved_mem_device_init(dev);
	if (ret)
		return dev_err_probe(dev, ret, "no memory-region for the ring\n");
	ret = devm_add_action_or_reset(dev, msp_release_ring, dev);
	if (ret)
		return ret;
	ret = dma_set_mask_and_coherent(dev, DMA_BIT_MASK(32));
	if (ret)
		return ret;
	/* zeroed: the silence ring is never written again */
	msp->pool = dmam_alloc_coherent(dev, MSP_BRG_POOL, &msp->pool_dma,
					GFP_KERNEL);
	if (!msp->pool)
		return -ENOMEM;
	/* 16-byte aligned, 32 bits, one 256 MiB window (one high nibble) */
	dma = msp->pool_dma;
	if (upper_32_bits(dma) || (dma & (MSP_BRG_ALIGN - 1)) ||
	    (dma >> 28) != ((dma + MSP_BRG_POOL - 1) >> 28))
		return dev_err_probe(dev, -EINVAL,
				     "pool %pad is out of the bridge's reach\n",
				     &dma);
	msp->pcm_dmab.dev.type = SNDRV_DMA_TYPE_DEV;
	msp->pcm_dmab.dev.dev = dev;
	msp->pcm_dmab.area = msp->pool;
	msp->pcm_dmab.addr = msp->pool_dma;
	msp->pcm_dmab.bytes = MSP_PCM_BUF_MAX;

	/* IRQF_NO_AUTOEN: the lines stay off until the island is up */
	ret = devm_request_irq(dev, msp->irq_brg, msp_brg_irq, IRQF_NO_AUTOEN,
			       "h726-msp-audbrg", msp);
	if (ret)
		return dev_err_probe(dev, ret, "AUDBRG interrupt\n");
	ret = devm_request_irq(dev, msp->irq_audif, msp_audif_irq,
			       IRQF_NO_AUTOEN, "h726-msp-audif", msp);
	if (ret)
		return dev_err_probe(dev, ret, "AUDIF interrupt\n");

	msp->brg = base;
	return 0;
}

static int msp_pcm_new(struct h726_msp *msp)
{
	struct snd_pcm *pcm;
	int ret;

	if (!msp->brg)
		return 0;

	ret = snd_pcm_new(msp->card, "H726 MSP", 0, 1, 0, &pcm);
	if (ret)
		return ret;
	pcm->private_data = msp;
	strscpy(pcm->name, "Speaker (DSP)", sizeof(pcm->name));
	snd_pcm_set_ops(pcm, SNDRV_PCM_STREAM_PLAYBACK, &msp_pcm_ops);
	msp->pcm = pcm;
	return 0;
}

/* ---- ALSA controls ------------------------------------------------------ */

static int msp_ctl_switch_info(struct snd_kcontrol *kctl,
			       struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_BOOLEAN;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = 1;
	return 0;
}

static int msp_ctl_input_get(struct snd_kcontrol *kctl,
			     struct snd_ctl_elem_value *uval)
{
	struct h726_msp *msp = snd_kcontrol_chip(kctl);

	mutex_lock(&msp->lock);
	uval->value.integer.value[0] = msp->input_on;
	mutex_unlock(&msp->lock);
	return 0;
}

static int msp_ctl_input_put(struct snd_kcontrol *kctl,
			     struct snd_ctl_elem_value *uval)
{
	struct h726_msp *msp = snd_kcontrol_chip(kctl);
	bool on = !!uval->value.integer.value[0];
	int ret = 0;

	mutex_lock(&msp->lock);
	if (on != msp->input_on) {
		msp->input_on = on;
		if (msp->running)
			ret = msp_dsp_update(msp, DSP_I2SIN1_CFG, BIT(15),
					     on ? BIT(15) : 0);
		if (!ret)
			ret = 1;
	}
	mutex_unlock(&msp->lock);
	return ret;
}

static int msp_ctl_mute_get(struct snd_kcontrol *kctl,
			    struct snd_ctl_elem_value *uval)
{
	struct h726_msp *msp = snd_kcontrol_chip(kctl);

	mutex_lock(&msp->lock);
	uval->value.integer.value[0] = !msp->muted;
	mutex_unlock(&msp->lock);
	return 0;
}

static int msp_ctl_mute_put(struct snd_kcontrol *kctl,
			    struct snd_ctl_elem_value *uval)
{
	struct h726_msp *msp = snd_kcontrol_chip(kctl);
	bool muted = !uval->value.integer.value[0];
	int ret = 0;

	mutex_lock(&msp->lock);
	if (muted != msp->muted) {
		u16 val = muted ? MSP_MUTE_VALUE : 0;

		msp->muted = muted;
		if (msp->running) {
			ret = msp_dsp_update(msp, DSP_MASTER_VOL_L,
					     MSP_VOL_MASK, val);
			if (!ret)
				ret = msp_dsp_update(msp, DSP_MASTER_VOL_R,
						     MSP_VOL_MASK, val);
		}
		if (!ret)
			ret = 1;
	}
	mutex_unlock(&msp->lock);
	return ret;
}

static int msp_ctl_vol_info(struct snd_kcontrol *kctl,
			    struct snd_ctl_elem_info *uinfo)
{
	uinfo->type = SNDRV_CTL_ELEM_TYPE_INTEGER;
	uinfo->count = 1;
	uinfo->value.integer.min = 0;
	uinfo->value.integer.max = MSP_VOL_MAX;
	return 0;
}

static int msp_ctl_vol_get(struct snd_kcontrol *kctl,
			   struct snd_ctl_elem_value *uval)
{
	struct h726_msp *msp = snd_kcontrol_chip(kctl);

	mutex_lock(&msp->lock);
	uval->value.integer.value[0] = msp->volume;
	mutex_unlock(&msp->lock);
	return 0;
}

static int msp_ctl_vol_put(struct snd_kcontrol *kctl,
			   struct snd_ctl_elem_value *uval)
{
	struct h726_msp *msp = snd_kcontrol_chip(kctl);
	long vol = clamp_t(long, uval->value.integer.value[0], 0, MSP_VOL_MAX);
	int ret = 0;

	mutex_lock(&msp->lock);
	if (vol != msp->volume) {
		u16 reg = msp_volume_to_reg(vol);

		msp->volume = vol;
		if (msp->running) {
			ret = msp_dsp_update(msp, DSP_VOLUME_L,
					     MSP_VOL_MASK, reg);
			if (!ret)
				ret = msp_dsp_update(msp, DSP_VOLUME_R,
						     MSP_VOL_MASK, reg);
		}
		if (!ret)
			ret = 1;
	}
	mutex_unlock(&msp->lock);
	return ret;
}

static const struct snd_kcontrol_new msp_controls[] = {
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name  = "HDMI Audio Switch",
		.info  = msp_ctl_switch_info,
		.get   = msp_ctl_input_get,
		.put   = msp_ctl_input_put,
	},
	{
		.iface = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name  = "HDMI Playback Switch",
		.info  = msp_ctl_switch_info,
		.get   = msp_ctl_mute_get,
		.put   = msp_ctl_mute_put,
	},
	{
		.iface  = SNDRV_CTL_ELEM_IFACE_MIXER,
		.name   = "HDMI Playback Volume",
		.access = SNDRV_CTL_ELEM_ACCESS_READWRITE |
			  SNDRV_CTL_ELEM_ACCESS_TLV_READ,
		.info   = msp_ctl_vol_info,
		.get    = msp_ctl_vol_get,
		.put    = msp_ctl_vol_put,
		.tlv.p  = msp_volume_tlv,
	},
};

/* ---- debugfs & sysfs ---------------------------------------------------- */

static int msp_status_show(struct seq_file *s, void *unused)
{
	struct h726_msp *msp = s->private;
	u16 ver = 0, minor = 0, ql = 0, qr = 0, i2s = 0;

	mutex_lock(&msp->lock);
	seq_printf(s, "running: %u\n", msp->running);
	seq_printf(s, "input_on: %u muted: %u volume: %ld\n",
		   msp->input_on, msp->muted, msp->volume);
	seq_printf(s, "mbox: st=%#010x route=%#010x\n",
		   readl(msp->mbox + MSP_MB_STATUS),
		   readl(msp->mbox + MSP_MB_ROUTE));
	seq_printf(s, "top: ctl=%#010x cfg=%#010x\n",
		   readl(msp->top + MSP_TOP_CTL),
		   readl(msp->top + MSP_TOP_CFG));
	if (msp->running) {
		msp_dsp_read(msp, DSP_VERSION, &ver, false);
		msp_dsp_read(msp, DSP_FW_MINOR, &minor, false);
		msp_dsp_read(msp, DSP_I2SIN1_CFG, &i2s, false);
		msp_dsp_read(msp, DSP_QPEAK_L, &ql, false);
		msp_dsp_read(msp, DSP_QPEAK_R, &qr, false);
		seq_printf(s, "dsp: ver=%#06x minor=%#06x i2sin1=%#06x qpeak=%#06x/%#06x\n",
			   ver, minor, i2s, ql, qr);
	}
	if (msp->brg && msp->running) {
		void __iomem *ch = msp->brg + MSP_BRG_ISTREAM(MSP_PCM_ISTREAM);
		const unsigned int n = MSP_PCM_ISTREAM;

		seq_printf(s, "pcm: %s, abpo %s, ring %pad + %zu, period %zu\n",
			   msp->pcm_running ? "running" : "idle",
			   msp->tx_on ? "on" : "off",
			   &msp->ring_dma, msp->ring_bytes, msp->period_bytes);
		seq_printf(s, "brg: start %#08x end %#08x step %#x cfg %#06x ptr %#08x high %#x\n",
			   readl(ch + MSP_BRG_START), readl(ch + MSP_BRG_END),
			   readl(ch + MSP_BRG_STEP), readl(ch + MSP_BRG_CFG),
			   readl(ch + MSP_BRG_PTR),
			   readl(msp->brg + MSP_BRG_HIGH_ADDR));
		seq_printf(s, "brg: irq_en %#x mask %#06x status %#06x; audif mask %#010x err %#010x clk %#010x data %#010x\n",
			   readl(msp->brg + MSP_BRG_GLOBAL_IRQ_EN),
			   readl(msp->brg + MSP_BRG_IRQ_MASK),
			   readl(msp->brg + MSP_BRG_IRQ_STATUS),
			   readl(msp->audif + MSP_AUDIF_IRQ_MASK),
			   readl(msp->audif + MSP_AUDIF_ERR_STATUS),
			   readl(msp->audif + MSP_AUDIF_ABPO_CLK(n)),
			   readl(msp->audif + MSP_AUDIF_ABPO_DATA(n)));
		seq_printf(s, "pcm: %u step irqs, %u frames sent, %u SCC errors, %u stalls\n",
			   msp->brg_irqs, msp->frames_sent, msp->abpo_errors,
			   msp->stalls);
	}
	mutex_unlock(&msp->lock);
	return 0;
}
DEFINE_SHOW_ATTRIBUTE(msp_status);

/*
 * debugfs "dsp": write "ADDR" to read a DSP register or "ADDR VAL" to write
 * one (hex); reading the file returns the last register read, "ADDR=VAL".
 */
static u16 msp_dbg_addr, msp_dbg_val;

static ssize_t msp_dsp_dbg_write(struct file *file, const char __user *ubuf,
				 size_t count, loff_t *ppos)
{
	struct h726_msp *msp = file_inode(file)->i_private;
	char buf[32];
	unsigned int addr, val;
	int n, ret = -EIO;

	if (count >= sizeof(buf))
		return -EINVAL;
	if (copy_from_user(buf, ubuf, count))
		return -EFAULT;
	buf[count] = 0;
	n = sscanf(buf, "%x %x", &addr, &val);
	if (n < 1 || addr > 0xffff || (n == 2 && val > 0xffff))
		return -EINVAL;

	mutex_lock(&msp->lock);
	if (msp->running) {
		if (n == 2)
			ret = msp_dsp_write(msp, addr, val);
		else
			ret = msp_dsp_read(msp, addr, &msp_dbg_val, false);
		msp_dbg_addr = addr;
		if (n == 2)
			msp_dbg_val = val;
	}
	mutex_unlock(&msp->lock);
	return ret ? ret : count;
}

static ssize_t msp_dsp_dbg_read(struct file *file, char __user *ubuf,
				size_t count, loff_t *ppos)
{
	char buf[16];
	int len = scnprintf(buf, sizeof(buf), "%04x=%04x\n",
			    msp_dbg_addr, msp_dbg_val);

	return simple_read_from_buffer(ubuf, count, ppos, buf, len);
}

static const struct file_operations msp_dsp_dbg_fops = {
	.owner	= THIS_MODULE,
	.open	= simple_open,
	.read	= msp_dsp_dbg_read,
	.write	= msp_dsp_dbg_write,
	.llseek	= default_llseek,
};

static ssize_t reset_store(struct device *dev, struct device_attribute *attr,
			   const char *buf, size_t count)
{
	struct h726_msp *msp = dev_get_drvdata(dev);
	int ret;

	mutex_lock(&msp->lock);
	ret = msp_bringup(msp);
	mutex_unlock(&msp->lock);
	return ret ? ret : count;
}
static DEVICE_ATTR_WO(reset);

static ssize_t online_show(struct device *dev, struct device_attribute *attr,
			   char *buf)
{
	struct h726_msp *msp = dev_get_drvdata(dev);
	bool running;

	mutex_lock(&msp->lock);
	running = msp->running;
	mutex_unlock(&msp->lock);
	return sysfs_emit(buf, "%u\n", running ? 1 : 0);
}
static DEVICE_ATTR_RO(online);

/* ---- probe / remove ----------------------------------------------------- */

static int msp_probe(struct platform_device *pdev)
{
	struct device *dev = &pdev->dev;
	const char *fw_name = MSP_FW_NAME;
	const struct firmware *fw;
	struct h726_msp *msp;
	size_t i;
	int ret;

	msp = devm_kzalloc(dev, sizeof(*msp), GFP_KERNEL);
	if (!msp)
		return -ENOMEM;

	msp->dev = dev;
	msp->input_on = true;
	msp->volume = MSP_VOL_MAX;
	platform_set_drvdata(pdev, msp);

	ret = devm_mutex_init(dev, &msp->lock);
	if (ret)
		return ret;

	msp->mbox = devm_platform_ioremap_resource_byname(pdev, "mailbox");
	if (IS_ERR(msp->mbox))
		return PTR_ERR(msp->mbox);
	msp->top = devm_platform_ioremap_resource_byname(pdev, "audio-top");
	if (IS_ERR(msp->top))
		return PTR_ERR(msp->top);
	msp->audif = devm_platform_ioremap_resource_byname(pdev, "audif");
	if (IS_ERR(msp->audif))
		return PTR_ERR(msp->audif);

	msp->ccu_audio = devm_ioremap(dev, H726_CCU_AUDIO_BASE,
				      H726_CCU_AUDIO_SIZE);
	if (!msp->ccu_audio)
		return -ENOMEM;
	msp->tvfe_top = devm_ioremap(dev, H726_TVFE_TOP_BASE,
				     H726_TVFE_TOP_SIZE);
	if (!msp->tvfe_top)
		return -ENOMEM;

	ret = msp_pcm_probe(msp, pdev);
	if (ret)
		return ret;

	of_property_read_string(dev->of_node, "firmware-name", &fw_name);
	ret = request_firmware(&fw, fw_name, dev);
	if (ret) {
		dev_warn(dev, "firmware \"%s\" not found (%d); extract from vendor libhalsound.so to enable HDMI audio\n",
			 fw_name, ret);
		return ret;
	}
	if (!fw->size || (fw->size % 4) ||
	    get_unaligned_be16(fw->data) != MSP_FW_MAGIC_ADDR ||
	    get_unaligned_be16(fw->data + 2) != MSP_FW_MAGIC_VAL) {
		dev_err(dev, "\"%s\" is not a valid MSPM patch (%zu bytes)\n",
			fw_name, fw->size);
		release_firmware(fw);
		return -EINVAL;
	}
	msp->fw = devm_kmemdup(dev, fw->data, fw->size, GFP_KERNEL);
	msp->fw_size = fw->size;
	release_firmware(fw);
	if (!msp->fw)
		return -ENOMEM;

	ret = snd_card_new(dev, SNDRV_DEFAULT_IDX1, "H726MSP", THIS_MODULE,
			   0, &msp->card);
	if (ret)
		return ret;

	strscpy(msp->card->driver, "h726-msp", sizeof(msp->card->driver));
	strscpy(msp->card->shortname, "H726 MSP DSP", sizeof(msp->card->shortname));
	strscpy(msp->card->longname, "Allwinner H726 MSP Audio DSP",
		sizeof(msp->card->longname));

	for (i = 0; i < ARRAY_SIZE(msp_controls); i++) {
		ret = snd_ctl_add(msp->card,
				  snd_ctl_new1(&msp_controls[i], msp));
		if (ret)
			goto err_card;
	}
	ret = msp_pcm_new(msp);
	if (ret)
		goto err_card;

	ret = snd_card_register(msp->card);
	if (ret)
		goto err_card;

	mutex_lock(&msp->lock);
	ret = msp_bringup(msp);
	mutex_unlock(&msp->lock);
	if (ret)
		dev_warn(dev, "initial DSP bring-up failed (%d); write to sysfs reset to retry\n",
			 ret);

	device_create_file(dev, &dev_attr_reset);
	device_create_file(dev, &dev_attr_online);
	msp->debugfs = debugfs_create_dir("h726-msp", NULL);
	debugfs_create_file("status", 0444, msp->debugfs, msp,
			    &msp_status_fops);
	debugfs_create_file("dsp", 0600, msp->debugfs, msp, &msp_dsp_dbg_fops);
	return 0;

err_card:
	snd_card_free(msp->card);
	return ret;
}

static void msp_remove(struct platform_device *pdev)
{
	struct h726_msp *msp = platform_get_drvdata(pdev);

	debugfs_remove_recursive(msp->debugfs);
	device_remove_file(&pdev->dev, &dev_attr_reset);
	device_remove_file(&pdev->dev, &dev_attr_online);
	if (msp->card)
		snd_card_free(msp->card);
	mutex_lock(&msp->lock);
	msp_pcm_island_lost(msp);
	mutex_unlock(&msp->lock);
}

static const struct of_device_id msp_of_match[] = {
	{ .compatible = "allwinner,sun50i-h726-msp" },
	{ }
};
MODULE_DEVICE_TABLE(of, msp_of_match);

static struct platform_driver h726_msp_driver = {
	.probe  = msp_probe,
	.remove = msp_remove,
	.driver = {
		.name = "sun50i-h726-msp",
		.of_match_table = msp_of_match,
	},
};
module_platform_driver(h726_msp_driver);

MODULE_AUTHOR("HY320F mainline Linux contributors");
MODULE_DESCRIPTION("Allwinner H726 Trident/VS MSP audio DSP driver (HDMI audio and the playback PCM)");
MODULE_LICENSE("GPL");
MODULE_FIRMWARE(MSP_FW_NAME);
