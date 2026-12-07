/*
 * OV7725 camera preview helper.
 */

#include "camera_preview.h"

#include <zephyr/devicetree.h>
#if defined(CONFIG_VIDEO)
#include <zephyr/drivers/i2c.h>
#include <zephyr/video/video.h>
#endif
#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(camera_preview, LOG_LEVEL_INF);

#if defined(CONFIG_VIDEO)
#if !DT_HAS_CHOSEN(zephyr_camera)
#error "No camera chosen in devicetree"
#endif
#endif

namespace {

CameraPreview cameraPreview;

#if defined(CONFIG_VIDEO)
constexpr uint8_t kOv7725RegCom3 = 0x0CU;
constexpr uint8_t kOv7725RegEdge1 = 0x90U;
constexpr uint8_t kOv7725RegEdge2 = 0x92U;
constexpr uint8_t kOv7725RegEdge3 = 0x93U;
constexpr uint8_t kOv7725RegBright = 0x9BU;
constexpr uint8_t kOv7725RegContrast = 0x9CU;
constexpr uint8_t kOv7725RegUsat = 0xA7U;
constexpr uint8_t kOv7725RegVsat = 0xA8U;

constexpr uint8_t kOv7725RegCom2 = 0x09U;
constexpr uint8_t kOv7725Com2SoftSleep = BIT(4);
constexpr uint8_t kOv7725Com2DriveMask = 0x03U;
constexpr uint8_t kOv7725Com3TriData = BIT(1);
constexpr uint8_t kOv7725Com3TriClock = BIT(2);

constexpr uint8_t kOv7725Com3HFlip = BIT(6);
constexpr uint8_t kOv7725Com3VFlip = BIT(7);

static const struct i2c_dt_spec ov7725Sensor = I2C_DT_SPEC_GET(DT_NODELABEL(ov7725));

/*
 * The OV7725 uses SCCB: the register-address write must be terminated with a
 * STOP before the read phase. This mirrors the sequence in the Zephyr driver.
 */
int sccbReadByte(const struct i2c_dt_spec *spec, uint8_t reg, uint8_t *value)
{
	struct i2c_msg msgs[2];

	msgs[0].buf = &reg;
	msgs[0].len = 1U;
	msgs[0].flags = I2C_MSG_WRITE | I2C_MSG_STOP;

	msgs[1].buf = value;
	msgs[1].len = 1U;
	msgs[1].flags = I2C_MSG_READ | I2C_MSG_STOP | I2C_MSG_RESTART;

	return i2c_transfer_dt(spec, msgs, 2);
}

int sccbWriteByte(const struct i2c_dt_spec *spec, uint8_t reg, uint8_t value)
{
	struct i2c_msg msgs[2];

	msgs[0].buf = &reg;
	msgs[0].len = 1U;
	msgs[0].flags = I2C_MSG_WRITE;

	msgs[1].buf = &value;
	msgs[1].len = 1U;
	msgs[1].flags = I2C_MSG_WRITE | I2C_MSG_STOP;

	return i2c_transfer_dt(spec, msgs, 2);
}
#endif

} /* namespace */

CameraPreview &CameraPreview::instance(void)
{
	return cameraPreview;
}

void CameraPreview::setSleep(bool sleep)
{
#if defined(CONFIG_VIDEO)
	uint8_t com2, com3;

	if (!device_is_ready(ov7725Sensor.bus) ||
	    sccbReadByte(&ov7725Sensor, kOv7725RegCom2, &com2) != 0 ||
	    sccbReadByte(&ov7725Sensor, kOv7725RegCom3, &com3) != 0) {
		LOG_WRN("OV7725 sleep: SCCB read failed");
		return;
	}

	if (sleep) {
		com3 |= (kOv7725Com3TriData | kOv7725Com3TriClock);
		com2 = (com2 & ~kOv7725Com2DriveMask) | kOv7725Com2SoftSleep;
		sccbWriteByte(&ov7725Sensor, kOv7725RegCom3, com3);
		sccbWriteByte(&ov7725Sensor, kOv7725RegCom2, com2);
	} else {
		com2 = (com2 & ~kOv7725Com2SoftSleep) | kOv7725Com2DriveMask;
		com3 &= ~(kOv7725Com3TriData | kOv7725Com3TriClock);
		sccbWriteByte(&ov7725Sensor, kOv7725RegCom2, com2);
		sccbWriteByte(&ov7725Sensor, kOv7725RegCom3, com3);
		k_msleep(10);
	}

	sccbReadByte(&ov7725Sensor, kOv7725RegCom2, &com2);
	sccbReadByte(&ov7725Sensor, kOv7725RegCom3, &com3);
	LOG_INF("OV7725 %s: COM2=0x%02x COM3=0x%02x", sleep ? "sleep" : "wake", com2, com3);
#else
	ARG_UNUSED(sleep);
#endif
}

bool CameraPreview::configureOrientation(void)
{
#if defined(CONFIG_VIDEO)
#if defined(CONFIG_CAMERA_MIRROR_HORIZONTAL) || defined(CONFIG_CAMERA_FLIP_VERTICAL)
	uint8_t com3;
	int err;

	if (!device_is_ready(ov7725Sensor.bus)) {
		LOG_ERR("OV7725 I2C bus is not ready");
		return false;
	}

	err = sccbReadByte(&ov7725Sensor, kOv7725RegCom3, &com3);
	if (err != 0) {
		LOG_ERR("Unable to read OV7725 COM3 (%d)", err);
		return false;
	}

	com3 &= ~(kOv7725Com3HFlip | kOv7725Com3VFlip);
#if defined(CONFIG_CAMERA_MIRROR_HORIZONTAL)
	com3 |= kOv7725Com3HFlip;
#endif
#if defined(CONFIG_CAMERA_FLIP_VERTICAL)
	com3 |= kOv7725Com3VFlip;
#endif

	err = sccbWriteByte(&ov7725Sensor, kOv7725RegCom3, com3);
	if (err != 0) {
		LOG_ERR("Unable to write OV7725 COM3 (%d)", err);
		return false;
	}

	LOG_INF("OV7725 orientation: COM3=0x%02x", com3);
#endif
#endif
	return true;
}

void CameraPreview::applyAdjustments(const CameraAdjustments &adjustments)
{
	adjustments_ = adjustments;

#if defined(CONFIG_VIDEO)
	uint8_t edge1;
	int err;

	if (!device_is_ready(ov7725Sensor.bus)) {
		LOG_WRN("OV7725 I2C bus is not ready; camera adjustments not applied");
		return;
	}

	/* Keep the reserved EDGE1 bits, but replace the edge-detection threshold. */
	if (sccbReadByte(&ov7725Sensor, kOv7725RegEdge1, &edge1) != 0) {
		LOG_ERR("Unable to read OV7725 EDGE1");
	} else {
		edge1 = (edge1 & 0xf0U) | (adjustments.sharpness & 0x0fU);
		err = sccbWriteByte(&ov7725Sensor, kOv7725RegEdge1, edge1);
		if (err != 0) {
			LOG_ERR("Unable to write OV7725 EDGE1 (%d)", err);
		}
	}

	const struct {
		uint8_t reg;
		uint8_t value;
	} regs[] = {
		{kOv7725RegBright, adjustments.brightness},
		{kOv7725RegContrast, adjustments.contrast},
		{kOv7725RegUsat, adjustments.saturation},
		{kOv7725RegVsat, adjustments.saturation},
		{kOv7725RegEdge2, (uint8_t)(adjustments.sharpness == 0U
					      ? 0U
					      : adjustments.sharpness / 2U)},
		{kOv7725RegEdge3, 0U},
	};

	for (const auto &reg : regs) {
		err = sccbWriteByte(&ov7725Sensor, reg.reg, reg.value);
		if (err != 0) {
			LOG_ERR("Unable to write OV7725 register 0x%02x (%d)", reg.reg, err);
		}
	}

	LOG_INF("OV7725 adjustments: bright=0x%02x contrast=0x%02x sat=0x%02x sharp=%u",
		adjustments.brightness, adjustments.contrast, adjustments.saturation,
		(unsigned int)adjustments.sharpness);
#endif
}

bool CameraPreview::requeueBuffers(void)
{
#if defined(CONFIG_VIDEO)
	struct video_buffer *vbuf;
	int err;

	while (video_dequeue(video_dev_, &vbuf, K_NO_WAIT) == 0 && vbuf != nullptr) {
		vbuf->type = VIDEO_BUF_TYPE_OUTPUT;
		err = video_enqueue(video_dev_, vbuf);
		if (err != 0) {
			LOG_ERR("Unable to requeue camera buffer (%d)", err);
			return false;
		}
	}
#endif
	return true;
}

bool CameraPreview::init(void)
{
#if defined(CONFIG_VIDEO)
	struct video_caps caps = {};
	struct video_format fmt = {};
	size_t frameSize;

	if (initialized_) {
		return available_;
	}

	video_dev_ = DEVICE_DT_GET(DT_CHOSEN(zephyr_camera));
	if (!device_is_ready(video_dev_)) {
		LOG_ERR("Camera device %s is not ready", video_dev_->name);
		return false;
	}

	caps.type = VIDEO_BUF_TYPE_OUTPUT;
	if (video_get_caps(video_dev_, &caps) != 0) {
		LOG_ERR("Unable to get camera capabilities");
		return false;
	}

	LOG_INF("Camera: %s", video_dev_->name);
	for (int i = 0; i < 8 && caps.format_caps[i].pixelformat != 0; ++i) {
		const struct video_format_cap *cap = &caps.format_caps[i];

		LOG_INF("  cap: %c%c%c%c %ux%u..%ux%u step %u/%u",
			(char)cap->pixelformat, (char)(cap->pixelformat >> 8),
			(char)(cap->pixelformat >> 16), (char)(cap->pixelformat >> 24),
			cap->width_min, cap->height_min, cap->width_max, cap->height_max,
			cap->width_step, cap->height_step);
	}

	fmt.type = VIDEO_BUF_TYPE_OUTPUT;
	if (video_get_format(video_dev_, &fmt) != 0) {
		LOG_ERR("Unable to get camera format");
		return false;
	}

	fmt.width = kWidth;
	fmt.height = kHeight;
	fmt.pixelformat = VIDEO_PIX_FMT_RGB565;

	if (video_set_format(video_dev_, &fmt) != 0) {
		LOG_ERR("Unable to set %dx%d RGB565 camera format", kWidth, kHeight);
		return false;
	}

	if (!configureOrientation()) {
		LOG_WRN("Unable to apply camera orientation; preview may be reversed");
	}

	applyAdjustments(AppSettings::instance().cameraAdjustments());

	frameSize = fmt.size;
	if (frameSize == 0U) {
		frameSize = (size_t)kWidth * (size_t)kHeight * sizeof(uint16_t);
	}

	LOG_INF("Camera format: %dx%d RGB565, %u bytes/frame", kWidth, kHeight,
		(unsigned int)frameSize);

	for (int i = 0; i < 2; ++i) {
		buffers_[i] = video_buffer_aligned_alloc(frameSize, CONFIG_VIDEO_BUFFER_POOL_ALIGN,
							 K_NO_WAIT);
		if (buffers_[i] == nullptr) {
			LOG_ERR("Unable to allocate camera buffer %d", i);
			if (i > 0 && buffers_[0] != nullptr) {
				video_buffer_release(buffers_[0]);
				buffers_[0] = nullptr;
			}
			return false;
		}
	}

	for (int i = 0; i < 2; ++i) {
		buffers_[i]->type = VIDEO_BUF_TYPE_OUTPUT;
		if (video_enqueue(video_dev_, buffers_[i]) != 0) {
			LOG_ERR("Unable to enqueue camera buffer %d", i);
			return false;
		}
	}

	img_dsc_.header.w = kWidth;
	img_dsc_.header.h = kHeight;
	img_dsc_.header.cf = LV_COLOR_FORMAT_NATIVE;
	img_dsc_.data_size = frameSize;
	img_dsc_.data = nullptr;

	initialized_ = true;
	available_ = true;
	lastFrameTimeUs_ = 0;

	return true;
#else
	initialized_ = true;
	available_ = false;
	return false;
#endif
}

bool CameraPreview::start(void)
{
#if defined(CONFIG_VIDEO)
	int err;

	if (!available_) {
		return false;
	}
	if (streaming_) {
		return true;
	}

	/*
	 * video_stream_stop() flushes every queued buffer to the output FIFO,
	 * so put them back before starting CSI again.
	 */
	if (!requeueBuffers()) {
		return false;
	}
	
	setSleep(false);

	err = video_stream_start(video_dev_, VIDEO_BUF_TYPE_OUTPUT);
	if (err != 0) {
		LOG_ERR("Unable to start camera stream (%d)", err);
		return false;
	}

	streaming_ = true;
	return true;
#else
	return false;
#endif
}

void CameraPreview::stop(void)
{
#if defined(CONFIG_VIDEO)
	int err;

	if (!available_ || !streaming_) {
		return;
	}

	if (pending_ != nullptr) {
		err = video_enqueue(video_dev_, pending_);
		if (err != 0) {
			LOG_ERR("Unable to return pending camera buffer (%d)", err);
		}
		pending_ = nullptr;
	}

	err = video_stream_stop(video_dev_, VIDEO_BUF_TYPE_OUTPUT);
	if (err != 0) {
		LOG_WRN("Unable to stop camera stream (%d)", err);
	}

	streaming_ = false;

	setSleep(true);
	
	if (!requeueBuffers()) {
		LOG_WRN("Unable to restore camera buffers after stop");
	}

	if (image_ != nullptr) {
		lv_image_set_src(image_, nullptr);
	}
#else
	streaming_ = false;
	if (image_ != nullptr) {
		lv_image_set_src(image_, nullptr);
	}
#endif
}

void CameraPreview::process(void)
{
#if defined(CONFIG_VIDEO)
	struct video_buffer *vbuf = nullptr;
	int err;

	if (!streaming_ || pending_ != nullptr || image_ == nullptr) {
		return;
	}

	int64_t now = k_uptime_get() * 1000;
	if (now - lastFrameTimeUs_ < kMinFrameIntervalUs) {
		return;
	}

	err = video_dequeue(video_dev_, &vbuf, K_NO_WAIT);
	if (err != 0 || vbuf == nullptr) {
		return;
	}

	pending_ = vbuf;
	img_dsc_.data = static_cast<const uint8_t *>(vbuf->buffer);
	lv_image_set_src(image_, &img_dsc_);
	lastFrameTimeUs_ = now;
#endif
}

void CameraPreview::afterDraw(void)
{
#if defined(CONFIG_VIDEO)
	int err;

	if (pending_ == nullptr) {
		return;
	}

	err = video_enqueue(video_dev_, pending_);
	if (err != 0) {
		LOG_ERR("Unable to requeue camera buffer (%d)", err);
	}

	pending_ = nullptr;
#endif
}

void CameraPreview::setImageObject(lv_obj_t *img)
{
	image_ = img;
}
