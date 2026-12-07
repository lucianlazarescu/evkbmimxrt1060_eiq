/*
 * OV7725 camera preview helper.
 *
 * All video and LVGL calls are made from the main/LVGL thread. Buffers are
 * dequeued without blocking and requeued only after LVGL has drawn the frame.
 */

#ifndef CAMERA_PREVIEW_H_
#define CAMERA_PREVIEW_H_

#include <lvgl.h>
#include <zephyr/device.h>
#if defined(CONFIG_VIDEO)
#include <zephyr/drivers/video.h>
#endif

#include "app_settings.h"

class CameraPreview {
public:
	CameraPreview() = default;

	static CameraPreview &instance();

	/** Soft-sleep the sensor and tri-state its outputs (frees the SAI pads). */
	static void setSleep(bool sleep);

	/** Resolve the chosen CSI device and allocate the capture buffers. */
	bool init();

	/** Start streaming. Call only while the camera screen is visible. */
	bool start();

	/** Stop streaming and return any held buffer to the driver. */
	void stop();

	/** Dequeue a frame and make it the source of the LVGL image. */
	void process();

	/** Requeue the displayed frame after lv_timer_handler(). */
	void afterDraw();

	/** Image widget owned by FotaUi; must be called before start(). */
	void setImageObject(lv_obj_t *img);

	/** Apply brightness/contrast/saturation/sharpness to the OV7725. */
	void applyAdjustments(const CameraAdjustments &adjustments);

	CameraAdjustments adjustments() const { return adjustments_; }

	bool available() const { return available_; }
	bool streaming() const { return streaming_; }

	static constexpr int kWidth = 640;
	static constexpr int kHeight = 480;
	static constexpr uint32_t kPreviewScale = 145;

private:
#if defined(CONFIG_VIDEO)
	const struct device *video_dev_ = nullptr;
	struct video_buffer *buffers_[2] = {nullptr, nullptr};
	struct video_buffer *pending_ = nullptr;
#endif

	lv_img_dsc_t img_dsc_{};
	lv_obj_t *image_ = nullptr;

	bool configureOrientation();
	bool requeueBuffers();

	CameraAdjustments adjustments_{};
	bool initialized_ = false;
	bool available_ = false;
	bool streaming_ = false;
	int64_t lastFrameTimeUs_ = 0;
	static constexpr int64_t kMinFrameIntervalUs = 66666;
};

#endif /* CAMERA_PREVIEW_H_ */
