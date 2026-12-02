/*
 * Copyright 2020-2022 NXP
 * All rights reserved.
 *
 * SPDX-License-Identifier: BSD-3-Clause
 */

/*
 * Zephyr adaptation:
 * - Audio hardware is initialized only when Func2/KWS is active.
 * - Pin muxing is switched at runtime between CSI camera and SAI/LPI2C1 audio.
 * - Microphone samples use Zephyr-managed EDMA while the camera is inactive.
 */

#include "eiq_micro.h"

#include <errno.h>
#include <string.h>

#include <zephyr/cache.h>
#include <zephyr/device.h>
#include <zephyr/drivers/dma.h>
#include <zephyr/drivers/i2c.h>
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/irq.h>
#include <zephyr/sys/util.h>

#include "fsl_clock.h"
#include "fsl_iomuxc.h"
#include "fsl_sai.h"

LOG_MODULE_REGISTER(eiq_micro, LOG_LEVEL_INF);

#define AUDIO_I2C_NODE DT_NODELABEL(lpi2c1)

namespace {

constexpr uint32_t kAudioSampleRate = 16000U;
constexpr uint8_t kWm8960Addr = 0x1AU;
constexpr uint32_t kSaiRxDmaChannel = 1U;
constexpr uint32_t kSaiRxDmaSlot = 19U;
constexpr uint32_t kRxDmaPreparedBlocks = 3U;

EIQ_Micro_t s_micro;
EIQ_IBufferAddrUpdater_t s_readyCallback;
static bool s_initialized;
static bool s_started;
static const struct device *s_edma = DEVICE_DT_GET(DT_NODELABEL(edma0));

/*
 * EDMA target. __nocache only takes effect with CONFIG_NOCACHE_MEMORY=y (set in
 * prj.conf); otherwise EIQ_MicroRead() invalidates the D-cache before copying.
 * 32-byte alignment = one Cortex-M7 cache line.
 */
static uint8_t s_audioBuffers[BUFFER_SIZE * BUFFER_NUM] __nocache __aligned(32);

struct AudioQueue {
	volatile uint32_t head;
	volatile uint32_t tail;
	uint8_t *start;
} s_queue;

/* WM8960 configured via direct Zephyr I2C register writes below. */

static uint16_t s_peakLevel;
K_SEM_DEFINE(s_audioBlockReady, 0, BUFFER_NUM);
static volatile uint32_t s_fifoOverruns;
static volatile uint32_t s_ringDrops;
static uint32_t s_reportedFifoOverruns;
static uint32_t s_reportedRingDrops;
static uint32_t s_lastOverrunLogTime;
static volatile uint32_t s_dmaBlocksSinceReport;
static uint32_t s_dmaWriteIndex;
static uint32_t s_dmaCompletedIndex;
static volatile int32_t s_dmaCallbackError;
static volatile uint32_t s_dmaCallbackCount;
static volatile uint32_t s_dmaCallbackChannel;
static volatile int32_t s_dmaCallbackStatus;
static volatile int32_t s_dmaReloadError;
static struct dma_block_config s_rxDmaBlock;
static struct dma_config s_rxDmaConfig;

static void saiRxDmaCallback(const struct device *dev, void *userData,
			     uint32_t channel, int status)
{
	ARG_UNUSED(userData);
	++s_dmaCallbackCount;
	s_dmaCallbackChannel = channel;
	s_dmaCallbackStatus = status;
	if ((dev != s_edma) || (channel != kSaiRxDmaChannel)) {
		return;
	}
	/* The MCUX EDMA driver reports -EIO for an intermediate completion in a
	 * noncyclic scatter-gather queue (transferDone is false).  The completed
	 * buffer is valid and must be queued before submitting its replacement. */
	if ((status < 0) && !((status == -EIO) && !s_rxDmaConfig.cyclic)) {
		s_dmaCallbackError = status;
		++s_fifoOverruns;
		return;
	}
	++s_dmaBlocksSinceReport;

	uint32_t key = irq_lock();
	const uint32_t completed = s_dmaCompletedIndex;
	s_dmaCompletedIndex = (s_dmaCompletedIndex + 1U) % BUFFER_NUM;
	const uint32_t nextHead = (completed + 1U) % BUFFER_NUM;
	/*
	 * The EDMA owns the kRxDmaPreparedBlocks buffers starting at nextHead, so
	 * the consumer may hold at most BUFFER_NUM - kRxDmaPreparedBlocks completed
	 * blocks. Drop the oldest one before tail can reach a buffer being filled.
	 */
	if (((nextHead + BUFFER_NUM - s_queue.tail) % BUFFER_NUM) >
	    (BUFFER_NUM - kRxDmaPreparedBlocks)) {
		s_queue.tail = (s_queue.tail + 1U) % BUFFER_NUM;
		++s_ringDrops;
	}
	s_queue.head = nextHead;
	const uint32_t nextDma = s_dmaWriteIndex;
	s_dmaWriteIndex = (s_dmaWriteIndex + 1U) % BUFFER_NUM;
	irq_unlock(key);
	k_sem_give(&s_audioBlockReady);

	const int ret = dma_reload(s_edma, kSaiRxDmaChannel,
			   (uint32_t)(uintptr_t)&DEMO_SAI->RDR[DEMO_SAI_CHANNEL],
			   (uint32_t)(uintptr_t)(s_queue.start + nextDma * BUFFER_SIZE), BUFFER_SIZE);
	if (ret != 0) {
		s_dmaReloadError = ret;
		++s_fifoOverruns;
	}
}

/* Audio settings snapshot type (matches app_settings.cpp). */
struct AudioAdjustmentsSnapshot {
	uint8_t micGain;
	uint8_t headphoneGain;
	uint8_t speakerGain;
};

extern "C" const AudioAdjustmentsSnapshot *app_settings_getAudioAdjustments(void);
extern "C" void wm8960SetMicGain(uint8_t gain);
extern "C" void wm8960SetHeadphoneGain(uint8_t gain);
extern "C" void wm8960SetSpeakerGain(uint8_t gain);

static void applySavedAudioSettings(void)
{
	const AudioAdjustmentsSnapshot *adj = app_settings_getAudioAdjustments();
	if (adj != nullptr) {
		wm8960SetMicGain(adj->micGain);
		wm8960SetHeadphoneGain(adj->headphoneGain);
		wm8960SetSpeakerGain(adj->speakerGain);
		LOG_INF("Applied saved audio gains: mic=0x%02x hp=0x%02x spk=0x%02x",
			adj->micGain, adj->headphoneGain, adj->speakerGain);
	}
}

Dims_t getResolution(void)
{
	return {BUFFER_NUM, BUFFER_SIZE};
}

bool isReady(void)
{
	return s_queue.tail != s_queue.head;
}

uint8_t *getReadyBuff(void)
{
	if (!isReady()) {
		return nullptr;
	}

	uint8_t *ready = s_queue.start + s_queue.tail * BUFFER_SIZE;
	s_queue.tail = (s_queue.tail + 1U) % BUFFER_NUM;
	return ready;
}

void setReadyCallback(EIQ_IBufferAddrUpdater_t updater)
{
	s_readyCallback = updater;
}

void notify(void)
{
	const uint32_t nextHead = (s_queue.head + 1U) % BUFFER_NUM;
	if (nextHead == s_queue.tail) {
		s_queue.tail = (s_queue.tail + 1U) % BUFFER_NUM;
	}
	s_queue.head = nextHead;
}

void start(void)
{
	/* Capture is started by EIQ_MicroStartCapture(). */
}

static void setPinMuxAudio(void)
{
	CLOCK_EnableClock(kCLOCK_Iomuxc);

	/* LPI2C1 on AD_B1_00/01 (shared with CSI). */
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_00_LPI2C1_SCL, 1U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_01_LPI2C1_SDA, 1U);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_00_LPI2C1_SCL, 0xD8B0U);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_01_LPI2C1_SDA, 0xD8B0U);

	/* SAI1 on AD_B1_09/12/13/14/15 (shared with CSI data lines). */
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_09_SAI1_MCLK, 1U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_12_SAI1_RX_DATA00, 1U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_13_SAI1_TX_DATA00, 1U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_14_SAI1_TX_BCLK, 1U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_15_SAI1_TX_SYNC, 1U);

	const uint32_t saiCfg = 0x10B0U;
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_09_SAI1_MCLK, saiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_12_SAI1_RX_DATA00, saiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_13_SAI1_TX_DATA00, saiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_14_SAI1_TX_BCLK, saiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_15_SAI1_TX_SYNC, saiCfg);
}

static void setPinMuxCamera(void)
{
	CLOCK_EnableClock(kCLOCK_Iomuxc);

	/* Restore shared I2C1/CSI pins used by camera. */
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_00_LPI2C1_SCL, 1U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_01_LPI2C1_SDA, 1U);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_00_LPI2C1_SCL, 0xD8B0U);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_01_LPI2C1_SDA, 0xD8B0U);

	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_04_CSI_PIXCLK, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_05_CSI_MCLK, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_06_CSI_VSYNC, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_07_CSI_HSYNC, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_08_CSI_DATA09, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_09_CSI_DATA08, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_10_CSI_DATA07, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_11_CSI_DATA06, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_12_CSI_DATA05, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_13_CSI_DATA04, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_14_CSI_DATA03, 0U);
	IOMUXC_SetPinMux(IOMUXC_GPIO_AD_B1_15_CSI_DATA02, 0U);

	const uint32_t csiCfg = 0x10B0U;
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_04_CSI_PIXCLK, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_05_CSI_MCLK, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_06_CSI_VSYNC, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_07_CSI_HSYNC, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_08_CSI_DATA09, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_09_CSI_DATA08, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_10_CSI_DATA07, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_11_CSI_DATA06, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_12_CSI_DATA05, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_13_CSI_DATA04, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_14_CSI_DATA03, csiCfg);
	IOMUXC_SetPinConfig(IOMUXC_GPIO_AD_B1_15_CSI_DATA02, csiCfg);
}

static status_t initAudioClocks(void)
{
	/* SAI1 needs Audio PLL/MCLK. Do NOT touch LPI2C1 clock mux/div here:
	 * Zephyr owns LPI2C1 for camera/touch and changing its root rate breaks
	 * subsequent OV7725 SCCB transactions.
	 */
	clock_audio_pll_config_t pllConfig = {};
	pllConfig.loopDivider = 32U;
	pllConfig.postDivider = 1U;
	pllConfig.numerator = 77U;
	pllConfig.denominator = 100U;

	CLOCK_InitAudioPll(&pllConfig);

	/* Same split as Zephyr's SAI1 node and the NXP SDK: /4 then /16 = /64
	 * (786.48 MHz -> 12.28875 MHz). Keeps the pre-divider input below 300 MHz.
	 */
	CLOCK_SetMux(kCLOCK_Sai1Mux, 2U); /* Audio PLL */
	CLOCK_SetDiv(kCLOCK_Sai1PreDiv, 3U);
	CLOCK_SetDiv(kCLOCK_Sai1Div, 15U);
	IOMUXC_GPR->GPR1 |= IOMUXC_GPR_GPR1_SAI1_MCLK_DIR_MASK;

	CLOCK_EnableClock(kCLOCK_Sai1);
	return kStatus_Success;
}

static status_t initSaiRx(void)
{
	SAI_Init(DEMO_SAI);

	/* On the RT1060 EVK the WM8960 master clocks are wired to SAI1_TX_BCLK and
	 * SAI1_TX_SYNC. Configure the TX block as an external-clock slave, then
	 * synchronize RX to TX so those incoming clocks drive the receive shifter.
	 * TX audio data is not used by KWS.
	 */
	sai_transceiver_t txConfig;
	SAI_GetClassicI2SConfig(&txConfig, DEMO_AUDIO_BIT_WIDTH, kSAI_Stereo,
				kSAI_Channel0Mask);
	txConfig.masterSlave = kSAI_Master;
	txConfig.syncMode = kSAI_ModeAsync;
	txConfig.bitClock.bclkSource =  kSAI_BclkSourceMclkOption1;   /* was left at 0 = bus clock */
	SAI_TxSetConfig(DEMO_SAI, &txConfig);

	sai_transceiver_t rxConfig;
	SAI_GetClassicI2SConfig(&rxConfig, DEMO_AUDIO_BIT_WIDTH, kSAI_MonoRight, kSAI_Channel0Mask);
	rxConfig.masterSlave = kSAI_Master;
	rxConfig.syncMode = kSAI_ModeSync;
	rxConfig.bitClock.bclkSource =  kSAI_BclkSourceMclkOption1;   /* was left at 0 = bus clock */

#if defined(FSL_FEATURE_SAI_HAS_FIFO) && (FSL_FEATURE_SAI_HAS_FIFO)
	rxConfig.fifo.fifoWatermark = 0U;
#endif

	uint32_t mclkSourceClockHz = CLOCK_GetFreq(kCLOCK_AudioPllClk) /
				     (CLOCK_GetDiv(kCLOCK_Sai1PreDiv) + 1U) /
				     (CLOCK_GetDiv(kCLOCK_Sai1Div) + 1U);
	SAI_TxSetBitClockRate(DEMO_SAI, mclkSourceClockHz, kAudioSampleRate, DEMO_AUDIO_BIT_WIDTH, 2U);
	SAI_RxSetConfig(DEMO_SAI, &rxConfig);
	SAI_RxSetBitClockRate(DEMO_SAI, mclkSourceClockHz, kAudioSampleRate, DEMO_AUDIO_BIT_WIDTH, 2U);
#if defined(FSL_FEATURE_SAI_HAS_FIFO_FUNCTION_AFTER_ERROR) && \
	(FSL_FEATURE_SAI_HAS_FIFO_FUNCTION_AFTER_ERROR)
	SAI_RxSetFIFOErrorContinue(DEMO_SAI, true);
#endif

	return kStatus_Success;
}

static status_t codecI2cWrite(uint8_t addr, uint8_t reg, uint8_t value)
{
	const struct device *i2c = DEVICE_DT_GET(AUDIO_I2C_NODE);
	if (!device_is_ready(i2c)) {
		return kStatus_Fail;
	}

	uint8_t buf[2] = {reg, value};
	int ret = i2c_write(i2c, buf, sizeof(buf), addr);
	return (ret == 0) ? kStatus_Success : kStatus_Fail;
}

static status_t codecI2cRead(uint8_t addr, uint8_t reg, uint8_t *value)
{
	const struct device *i2c = DEVICE_DT_GET(AUDIO_I2C_NODE);
	if (!device_is_ready(i2c)) {
		return kStatus_Fail;
	}

	int ret = i2c_write_read(i2c, addr, &reg, 1U, value, 1U);
	return (ret == 0) ? kStatus_Success : kStatus_Fail;
}

/* Minimal WM8960 access over Zephyr I2C so audio capture does not depend on
 * SDK component glue that may conflict with Zephyr drivers.
 */
static status_t wm8960WriteReg(uint8_t reg, uint16_t value)
{
	uint8_t wmReg = (uint8_t)((reg << 1U) | ((value >> 8U) & 1U));
	uint8_t wmVal = (uint8_t)(value & 0xFFU);
	return codecI2cWrite(kWm8960Addr, wmReg, wmVal);
}

static status_t initWm8960Record(void)
{
	/* WM8960 master, 16 kHz / 16-bit I2S, MCLK = 12.28875 MHz from SAI1.
	 * Values follow the NXP WM8960 driver/reference KWS path:
	 * sysclk/mclk 12.28875 MHz, sample 16 kHz, 16-bit => BCLKDIV 48, ADCDIV 768.
	 */
	static const struct {
		uint8_t reg;
		uint16_t val;
	} seq[] = {
		{0x0F, 0x000}, /* Reset */
		{0x19, 0x0C0}, /* POWER1: VMID=50k and VREF; let the reference stabilize */
		{0x19, 0x0FE}, /* POWER1: enable analog inputs, ADCs, and mic bias */
		{0x1A, 0x1F8}, /* POWER2: DACL, DACR, LOUT1, ROUT1, SPKL, SPKR */
		{0x2F, 0x03C}, /* POWER3: LMIC, RMIC, LOMIX, ROMIX */
		{0x09, 0x040}, /* IFACE2: ADCLRC shared */
		{0x04, 0x000}, /* CLOCK1: select external MCLK (not the unconfigured PLL) */
		{0x08, 0x1CC}, /* CLOCK2: BCLKDIV=/48 (reg divider 12), DCLKDIV */
		{0x07, 0x002}, /* IFACE1: master, I2S, 16-bit */
		{0x04, 0x0D8}, /* CLOCK1: ADCDIV/DACDIV for /768, external MCLK selected */
		{0x22, 0x100}, /* LOUTMIX: LD2LO */
		{0x25, 0x100}, /* ROUTMIX: RD2RO */
		{0x20, 0x138}, /* LINPATH: LIN3BOOST, connect to boost, MIC2B */
		{0x21, 0x138}, /* RINPATH: RIN3BOOST, connect to boost, MIC2B */
		{0x00, 0x117}, /* LINVOL: 0 dB, update */
		{0x01, 0x117}, /* RINVOL: 0 dB, update */
		{0x15, 0x1C3}, /* LADC: 0 dB, update */
		{0x16, 0x1C3}, /* RADC: 0 dB, update */
		{0x05, 0x000}, /* DACCTL1: unmute */
	};

	for (size_t i = 0; i < ARRAY_SIZE(seq); ++i) {
		status_t status = wm8960WriteReg(seq[i].reg, seq[i].val);
		if (status != kStatus_Success) {
			LOG_ERR("WM8960 write failed at reg 0x%02x", seq[i].reg);
			return status;
		}
		k_msleep(1);
		if (seq[i].reg == 0x19 && seq[i].val == 0x0C0) {
			/* WM8960 requires VMID/VREF to settle before enabling analog blocks. */
			k_msleep(100);
		}
	}

	/* Apply saved audio gain settings */
	applySavedAudioSettings();

	LOG_INF("WM8960 configured: master, 16kHz 16-bit I2S, record path enabled");
	return kStatus_Success;
}

/*
 * One-shot SAI probe, run with DMA off: enable RX, poll the FIFO for 50 ms and
 * log how many words really arrive (16 kHz mono => ~800), the raw 32-bit words
 * and the key SAI registers. Remove once capture is verified.
 */
static void probeSaiRx(void)
{
	I2S_Type *b = DEMO_SAI;
	uint32_t first[8] = {};
	uint32_t words = 0U;

	b->RCSR |= I2S_RCSR_FR_MASK;
	SAI_RxSetChannelFIFOMask(b, kSAI_Channel0Mask);
	SAI_RxEnable(b, true);
	k_msleep(5);

	const uint32_t t0 = k_cycle_get_32();
	const uint32_t span = k_us_to_cyc_floor32(50000U);

	while ((k_cycle_get_32() - t0) < span) {
		if ((SAI_RxGetStatusFlag(b) & kSAI_FIFORequestFlag) != 0U) {
			const uint32_t w = b->RDR[DEMO_SAI_CHANNEL];

			if (words < ARRAY_SIZE(first)) {
				first[words] = w;
			}
			++words;
		}
	}

	LOG_INF("SAI probe: %u words in 50 ms (16 kHz mono expects ~800), RCSR=0x%08x TCSR=0x%08x",
		(unsigned int)words, (unsigned int)b->RCSR, (unsigned int)b->TCSR);
	LOG_INF("SAI probe: first words %08x %08x %08x %08x %08x %08x %08x %08x",
		(unsigned int)first[0], (unsigned int)first[1], (unsigned int)first[2],
		(unsigned int)first[3], (unsigned int)first[4], (unsigned int)first[5],
		(unsigned int)first[6], (unsigned int)first[7]);
	LOG_INF("SAI regs: TCR2=%08x TCR4=%08x TCR5=%08x RCR2=%08x RCR3=%08x RCR4=%08x RCR5=%08x RMR=%08x",
		(unsigned int)b->TCR2, (unsigned int)b->TCR4, (unsigned int)b->TCR5,
		(unsigned int)b->RCR2, (unsigned int)b->RCR3, (unsigned int)b->RCR4,
		(unsigned int)b->RCR5, (unsigned int)b->RMR);

	SAI_RxEnable(b, false);
	SAI_RxClearStatusFlags(b, kSAI_FIFOErrorFlag | kSAI_SyncErrorFlag | kSAI_WordStartFlag);
	b->RCSR |= I2S_RCSR_FR_MASK;
}

} /* namespace */



extern "C" {

EIQ_Micro_t *EIQ_MicroInit(void)
{
	if (s_initialized) {
		return &s_micro;
	}

	s_micro.base.getResolution = getResolution;
	s_micro.base.notify = notify;
	s_micro.base.start = start;
	s_micro.setReadyCallback = setReadyCallback;
	s_micro.getReadyBuff = getReadyBuff;
	s_micro.isReady = isReady;
	s_queue.start = s_audioBuffers;
	s_queue.head = 0U;
	s_queue.tail = 0U;
	s_initialized = true;
	return &s_micro;
}

status_t EIQ_MicroStartCapture(void)
{
	if (s_started) {
		return kStatus_Success;
	}
	if (!device_is_ready(s_edma)) {
		LOG_ERR("Zephyr EDMA device is not ready");
		return kStatus_Fail;
	}

	setPinMuxAudio();
	status_t status = initAudioClocks();
	if (status != kStatus_Success) {
		return status;
	}

	const struct device *i2c = DEVICE_DT_GET(AUDIO_I2C_NODE);
	if (!device_is_ready(i2c)) {
		LOG_ERR("LPI2C1 is not ready for WM8960");
		setPinMuxCamera();
		return kStatus_Fail;
	}

	status = initSaiRx();
	if (status != kStatus_Success) {
		setPinMuxCamera();
		return status;
	}

	status = initWm8960Record();
	if (status != kStatus_Success) {
		LOG_ERR("WM8960 init failed");
		SAI_RxEnable(DEMO_SAI, false);
		setPinMuxCamera();
		return status;
	}

	probeSaiRx();

	memset(s_audioBuffers, 0, sizeof(s_audioBuffers));
	s_queue.head = 0U;
	s_queue.tail = 0U;
	s_peakLevel = 0U;
	s_dmaWriteIndex = 1U;
	s_dmaCompletedIndex = 0U;
	s_dmaCallbackError = 0;
	s_dmaCallbackCount = 0U;
	s_dmaCallbackChannel = UINT32_MAX;
	s_dmaCallbackStatus = INT32_MIN;
	s_dmaReloadError = 0;
	s_fifoOverruns = 0U;
	s_ringDrops = 0U;
	s_reportedFifoOverruns = 0U;
	s_reportedRingDrops = 0U;
	s_lastOverrunLogTime = k_uptime_get_32();
	s_dmaBlocksSinceReport = 0U;
	k_sem_reset(&s_audioBlockReady);
	memset(&s_rxDmaBlock, 0, sizeof(s_rxDmaBlock));
	s_rxDmaBlock.block_size = BUFFER_SIZE;
	s_rxDmaBlock.source_address = (uint32_t)(uintptr_t)&DEMO_SAI->RDR[DEMO_SAI_CHANNEL];
	s_rxDmaBlock.dest_address = (uint32_t)(uintptr_t)s_audioBuffers;
	s_rxDmaBlock.source_addr_adj = DMA_ADDR_ADJ_NO_CHANGE;
	s_rxDmaBlock.dest_addr_adj = DMA_ADDR_ADJ_INCREMENT;
	s_rxDmaBlock.source_gather_en = 1U;
	memset(&s_rxDmaConfig, 0, sizeof(s_rxDmaConfig));
	s_rxDmaConfig.dma_slot = kSaiRxDmaSlot;
	s_rxDmaConfig.channel_direction = PERIPHERAL_TO_MEMORY;
	s_rxDmaConfig.complete_callback_en = 1U;
	/* Queue ordinary EDMA transfers.  The cyclic loop mode continuously
	 * recirculates TCDs on this EDMA revision and does not preserve the SAI
	 * request pacing required for a 16 kHz microphone stream. */
	s_rxDmaConfig.cyclic = 0U;
	s_rxDmaConfig.source_data_size = sizeof(uint16_t);
	s_rxDmaConfig.dest_data_size = sizeof(uint16_t);
	s_rxDmaConfig.source_burst_length = sizeof(uint16_t);
	s_rxDmaConfig.dest_burst_length = sizeof(uint16_t);
	s_rxDmaConfig.block_count = 1U;
	s_rxDmaConfig.head_block = &s_rxDmaBlock;
	s_rxDmaConfig.dma_callback = saiRxDmaCallback;
	int dmaRet = dma_config(s_edma, kSaiRxDmaChannel, &s_rxDmaConfig);
	if (dmaRet != 0) {
		LOG_ERR("Could not configure SAI RX EDMA channel (%d)", dmaRet);
		setPinMuxCamera();
		return kStatus_Fail;
	}
	/* Preload three receive blocks, as Zephyr's SAI driver does, so eDMA
	 * always has spare TCDs while the completion callback queues the next one.
	 */
	for (uint32_t i = 1U; i < kRxDmaPreparedBlocks; ++i) {
		dmaRet = dma_reload(s_edma, kSaiRxDmaChannel,
				    (uint32_t)(uintptr_t)&DEMO_SAI->RDR[DEMO_SAI_CHANNEL],
				    (uint32_t)(uintptr_t)(s_audioBuffers + i * BUFFER_SIZE),
				    BUFFER_SIZE);
		if (dmaRet != 0) {
			LOG_ERR("Could not queue SAI RX EDMA block %u (%d)", i, dmaRet);
			(void)dma_stop(s_edma, kSaiRxDmaChannel);
			setPinMuxCamera();
			return kStatus_Fail;
		}
	}
	s_dmaWriteIndex = kRxDmaPreparedBlocks;
	dmaRet = dma_start(s_edma, kSaiRxDmaChannel);
	if (dmaRet != 0) {
		LOG_ERR("Could not start SAI RX EDMA channel (%d)", dmaRet);
		setPinMuxCamera();
		return kStatus_Fail;
	}
	s_started = true;
	/* Match the Zephyr SAI RX start sequence: clear FIFO state, enable the
	 * selected FIFO and then enable SAI's DMA request and receiver.
	 */
	DEMO_SAI->RCSR |= I2S_RCSR_FR_MASK;
	SAI_RxEnableDMA(DEMO_SAI, kSAI_FIFORequestDMAEnable, true);
	SAI_RxSetChannelFIFOMask(DEMO_SAI, kSAI_Channel0Mask);
	SAI_RxEnable(DEMO_SAI, true);
	LOG_INF("Audio capture started (SAI1 RX EDMA, %u Hz, %u-byte blocks)",
		kAudioSampleRate, (unsigned int)BUFFER_SIZE);
	return kStatus_Success;
}

void EIQ_MicroStopCapture(void)
{
	if (!s_started) {
		return;
	}

	SAI_RxEnable(DEMO_SAI, false);
	SAI_RxEnableDMA(DEMO_SAI, kSAI_FIFORequestDMAEnable, false);
	(void)dma_stop(s_edma, kSaiRxDmaChannel);
	SAI_RxSoftwareReset(DEMO_SAI, kSAI_ResetTypeSoftware);
	s_started = false;
	/* Wake a reader that is blocked in EIQ_MicroRead(). */
	k_sem_give(&s_audioBlockReady);
	setPinMuxCamera();
	LOG_INF("Audio capture stopped; CSI pin mux restored");
}

status_t EIQ_MicroRead(int16_t *dstData, size_t sampleCount)
{
	if ((dstData == nullptr) || (sampleCount != (BUFFER_SIZE / sizeof(int16_t)))) {
		return kStatus_InvalidArgument;
	}
	if (!s_started) {
		return kStatus_Fail;
	}

	while (s_started) {
		if (k_sem_take(&s_audioBlockReady, K_MSEC(1000)) != 0) {
			struct dma_status dmaStatus = {};
			const int dmaRet = dma_get_status(s_edma, kSaiRxDmaChannel, &dmaStatus);
			LOG_ERR("Timed out waiting for microphone audio (RCSR=0x%08x, "
				"DMA ret=%d busy=%u pending=%u cb_count=%u cb_channel=%u "
				"cb_status=%d callback_error=%d reload_error=%d)",
				(unsigned int)DEMO_SAI->RCSR, dmaRet, dmaStatus.busy,
				(unsigned int)dmaStatus.pending_length, s_dmaCallbackCount,
				s_dmaCallbackChannel, s_dmaCallbackStatus, s_dmaCallbackError,
				s_dmaReloadError);
			return kStatus_Fail;
		}

		uint32_t key = irq_lock();
		if (s_queue.tail == s_queue.head) {
			/* A queued semaphore token can outlive a block dropped at overflow. */
			irq_unlock(key);
			continue;
		}
		const uint32_t tail = s_queue.tail;
#if !defined(CONFIG_NOCACHE_MEMORY) && defined(CONFIG_DCACHE)
		sys_cache_data_invd_range(s_queue.start + tail * BUFFER_SIZE, BUFFER_SIZE);
#endif
		memcpy(dstData, s_queue.start + tail * BUFFER_SIZE, BUFFER_SIZE);
		s_queue.tail = (tail + 1U) % BUFFER_NUM;
		irq_unlock(key);
		break;
	}
	if (!s_started) {
		return kStatus_Fail;
	}

	uint16_t peak = 0U;
	for (size_t i = 0; i < sampleCount; ++i) {
		const int32_t value = dstData[i];
		const uint32_t magnitude = (uint32_t)((value < 0) ? -value : value);
		if (magnitude > peak) {
			peak = (uint16_t)magnitude;
		}
	}
	s_peakLevel = peak;

	if (s_readyCallback != nullptr) {
		s_readyCallback((uint32_t)dstData);
	}
	/* Always-on health report every 5 s. A healthy stream is 25 blocks/s with no drops. */
	const uint32_t now = k_uptime_get_32();
	if ((now - s_lastOverrunLogTime) >= 5000U) {
		const uint32_t elapsedMs = now - s_lastOverrunLogTime;
		const uint32_t key = irq_lock();
		const uint32_t blocks = s_dmaBlocksSinceReport;
		s_dmaBlocksSinceReport = 0U;
		irq_unlock(key);
		const uint32_t blocksPerSecond = (blocks * 1000U) / elapsedMs;
		const uint32_t expected = (kAudioSampleRate * sizeof(int16_t)) / BUFFER_SIZE;
		const bool unhealthy = (s_fifoOverruns != s_reportedFifoOverruns) ||
				       (s_ringDrops != s_reportedRingDrops);

		if (unhealthy) {
			LOG_WRN("Microphone capture: %u DMA blocks/s (expect %u), "
				"DMA/SAI errors=%u, ring drops=%u",
				(unsigned int)blocksPerSecond, (unsigned int)expected,
				(unsigned int)s_fifoOverruns, (unsigned int)s_ringDrops);
		} else {
			LOG_INF("Microphone capture: %u DMA blocks/s (expect %u), no errors",
				(unsigned int)blocksPerSecond, (unsigned int)expected);
		}
		s_reportedFifoOverruns = s_fifoOverruns;
		s_reportedRingDrops = s_ringDrops;
		s_lastOverrunLogTime = now;
	}
	return kStatus_Success;
}

uint16_t EIQ_MicroGetPeakLevel(void)
{
	return s_peakLevel;
}

/* WM8960 runtime gain control (called from UI thread) */
extern "C" void wm8960SetMicGain(uint8_t gain)
{
	if (gain > 63) gain = 63;
	/* Left input volume (R0): LINVOL = 0x100 | (gain & 0x3F) */
	/* Right input volume (R1): RINVOL = 0x100 | (gain & 0x3F) */
	/* Gain range: 0x00 (-12dB) to 0x3F (+35.25dB) in 0.75dB steps */
	uint16_t val = 0x100 | (gain & 0x3F);
	wm8960WriteReg(0x00, val);
	wm8960WriteReg(0x01, val);
}

extern "C" void wm8960SetHeadphoneGain(uint8_t gain)
{
	if (gain > 127) gain = 127;
	/* Left headphone volume (R2): LOUT1VOL = 0x100 | (gain & 0x7F) */
	/* Right headphone volume (R3): ROUT1VOL = 0x100 | (gain & 0x7F) */
	/* Gain range: 0x00 (-57dB) to 0x7F (0dB) in 1dB steps, 0x80-0xFF = 0dB */
	uint16_t val = 0x100 | (gain & 0x7F);
	wm8960WriteReg(0x02, val);
	wm8960WriteReg(0x03, val);
}

extern "C" void wm8960SetSpeakerGain(uint8_t gain)
{
	if (gain > 127) gain = 127;
	/* Left speaker volume (R22): LOUT2VOL = 0x100 | (gain & 0x7F) */
	/* Right speaker volume (R23): ROUT2VOL = 0x100 | (gain & 0x7F) */
	uint16_t val = 0x100 | (gain & 0x7F);
	wm8960WriteReg(0x22, val);
	wm8960WriteReg(0x23, val);
}



} /* extern "C" */
