/*
 * Linux V4L2 + TCP raw-RGB565 camera preview implementation for native_sim.
 */

#include "camera_preview.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <linux/videodev2.h>
#include <netinet/in.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <unistd.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>
#include <zephyr/sys/util.h>

LOG_MODULE_REGISTER(camera_preview_v4l2, LOG_LEVEL_INF);

namespace {

enum class BackendMode {
	None,
	V4l2,
	TcpRawRgb565,
};

CameraPreview cameraPreview;

struct V4l2MmapBuf {
	void *start = nullptr;
	size_t length = 0U;
};

constexpr const char *kDefaultV4l2Device = "/dev/video0";
constexpr uint16_t kDefaultStreamPort = 5000U;
constexpr uint32_t kV4l2BufferCount = 2U;

BackendMode activeBackend = BackendMode::None;

int v4l2Fd = -1;
V4l2MmapBuf v4l2Buffers[kV4l2BufferCount];
uint32_t v4l2Width = 0U;
uint32_t v4l2Height = 0U;
uint32_t v4l2PixelFormat = 0U;
bool v4l2Streaming = false;

int tcpListenFd = -1;
int tcpClientFd = -1;
size_t tcpFramePos = 0U;

uint8_t *rgb565Buf = nullptr;
size_t rgb565Size = 0U;

int xioctl(int fd, unsigned long request, void *arg)
{
	int r;

	do {
		r = ioctl(fd, request, arg);
	} while (r == -1 && errno == EINTR);

	return r;
}

uint16_t clampToUint8(int val)
{
	if (val < 0) {
		return 0U;
	}
	if (val > 255) {
		return 255U;
	}
	return (uint16_t)val;
}

uint16_t rgb888ToRgb565(uint8_t r, uint8_t g, uint8_t b)
{
	uint16_t r5 = (uint16_t)(r >> 3) & 0x1FU;
	uint16_t g6 = (uint16_t)(g >> 2) & 0x3FU;
	uint16_t b5 = (uint16_t)(b >> 3) & 0x1FU;

	return (uint16_t)((r5 << 11) | (g6 << 5) | b5);
}

void yuyvToRgb565Frame(const uint8_t *src, uint32_t srcW, uint32_t srcH,
		      uint16_t *dst, uint32_t dstW, uint32_t dstH)
{
	for (uint32_t y = 0U; y < dstH; ++y) {
		uint32_t sy = (srcH > 0U) ? ((y * srcH) / dstH) : 0U;
		const uint8_t *row = src + (sy * srcW * 2U);

		for (uint32_t x = 0U; x < dstW; ++x) {
			uint32_t sx = (srcW > 0U) ? ((x * srcW) / dstW) : 0U;
			uint32_t pairIdx = (sx / 2U) * 4U;

			int y0 = (int)row[pairIdx + 0U];
			int u = (int)row[pairIdx + 1U] - 128;
			int y1 = (int)row[pairIdx + 2U];
			int v = (int)row[pairIdx + 3U] - 128;

			int yVal = ((sx & 1U) == 0U) ? y0 : y1;
			int c = yVal - 16;
			if (c < 0) {
				c = 0;
			}

			int r = (298 * c + 409 * v + 128) >> 8;
			int g = (298 * c - 100 * u - 208 * v + 128) >> 8;
			int b = (298 * c + 516 * u + 128) >> 8;

			dst[y * dstW + x] = rgb888ToRgb565(clampToUint8(r),
							  clampToUint8(g),
							  clampToUint8(b));
		}
	}
}

void cleanupAll(void)
{
	if (v4l2Fd >= 0 && v4l2Streaming) {
		enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		xioctl(v4l2Fd, VIDIOC_STREAMOFF, &type);
		v4l2Streaming = false;
	}

	for (uint32_t i = 0U; i < kV4l2BufferCount; ++i) {
		if (v4l2Buffers[i].start != nullptr && v4l2Buffers[i].length > 0U) {
			munmap(v4l2Buffers[i].start, v4l2Buffers[i].length);
			v4l2Buffers[i].start = nullptr;
			v4l2Buffers[i].length = 0U;
		}
	}

	if (v4l2Fd >= 0) {
		close(v4l2Fd);
		v4l2Fd = -1;
	}

	if (tcpClientFd >= 0) {
		close(tcpClientFd);
		tcpClientFd = -1;
	}

	if (tcpListenFd >= 0) {
		close(tcpListenFd);
		tcpListenFd = -1;
	}

	tcpFramePos = 0U;

	if (rgb565Buf != nullptr) {
		free(rgb565Buf);
		rgb565Buf = nullptr;
		rgb565Size = 0U;
	}

	activeBackend = BackendMode::None;
}

bool initV4l2(const char *devPath)
{
	v4l2Fd = open(devPath, O_RDWR | O_NONBLOCK);
	if (v4l2Fd < 0) {
		return false;
	}

	struct v4l2_capability cap = {};
	if (xioctl(v4l2Fd, VIDIOC_QUERYCAP, &cap) != 0 ||
	    (cap.capabilities & V4L2_CAP_VIDEO_CAPTURE) == 0U ||
	    (cap.capabilities & V4L2_CAP_STREAMING) == 0U) {
		cleanupAll();
		return false;
	}

	struct v4l2_format fmt = {};
	fmt.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	fmt.fmt.pix.width = CameraPreview::kWidth;
	fmt.fmt.pix.height = CameraPreview::kHeight;
	fmt.fmt.pix.pixelformat = V4L2_PIX_FMT_YUYV;
	fmt.fmt.pix.field = V4L2_FIELD_NONE;

	if (xioctl(v4l2Fd, VIDIOC_S_FMT, &fmt) != 0 ||
	    fmt.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV) {
		cleanupAll();
		return false;
	}

	v4l2Width = fmt.fmt.pix.width;
	v4l2Height = fmt.fmt.pix.height;
	v4l2PixelFormat = fmt.fmt.pix.pixelformat;

	struct v4l2_requestbuffers req = {};
	req.count = kV4l2BufferCount;
	req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
	req.memory = V4L2_MEMORY_MMAP;

	if (xioctl(v4l2Fd, VIDIOC_REQBUFS, &req) != 0 || req.count < 1U) {
		cleanupAll();
		return false;
	}

	for (uint32_t i = 0U; i < kV4l2BufferCount; ++i) {
		struct v4l2_buffer buf = {};
		buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		buf.memory = V4L2_MEMORY_MMAP;
		buf.index = i;

		if (xioctl(v4l2Fd, VIDIOC_QUERYBUF, &buf) != 0) {
			cleanupAll();
			return false;
		}

		v4l2Buffers[i].length = buf.length;
		v4l2Buffers[i].start = mmap(nullptr, buf.length, PROT_READ | PROT_WRITE,
					     MAP_SHARED, v4l2Fd, buf.m.offset);
		if (v4l2Buffers[i].start == MAP_FAILED) {
			v4l2Buffers[i].start = nullptr;
			cleanupAll();
			return false;
		}
	}

	for (uint32_t i = 0U; i < kV4l2BufferCount; ++i) {
		struct v4l2_buffer buf = {};
		buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		buf.memory = V4L2_MEMORY_MMAP;
		buf.index = i;

		if (xioctl(v4l2Fd, VIDIOC_QBUF, &buf) != 0) {
			cleanupAll();
			return false;
		}
	}

	activeBackend = BackendMode::V4l2;
	return true;
}

bool initTcpStream(void)
{
	uint16_t port = kDefaultStreamPort;
	const char *portEnv = getenv("CAMERA_STREAM_PORT");
	if (portEnv != nullptr && portEnv[0] != '\0') {
		int parsed = atoi(portEnv);
		if (parsed > 0 && parsed <= 65535) {
			port = (uint16_t)parsed;
		}
	}

	tcpListenFd = socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK, 0);
	if (tcpListenFd < 0) {
		LOG_WRN("TCP camera socket() failed (%s)", strerror(errno));
		return false;
	}

	int reuse = 1;
	setsockopt(tcpListenFd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

	struct sockaddr_in addr = {};
	addr.sin_family = AF_INET;
	addr.sin_addr.s_addr = htonl(INADDR_ANY);
	addr.sin_port = htons(port);

	if (bind(tcpListenFd, reinterpret_cast<struct sockaddr *>(&addr), sizeof(addr)) != 0) {
		LOG_WRN("TCP camera bind(:%u) failed (%s)", (unsigned int)port, strerror(errno));
		cleanupAll();
		return false;
	}

	if (listen(tcpListenFd, 1) != 0) {
		LOG_WRN("TCP camera listen(:%u) failed (%s)", (unsigned int)port, strerror(errno));
		cleanupAll();
		return false;
	}

	activeBackend = BackendMode::TcpRawRgb565;
	LOG_INF("Waiting for raw RGB565 (%dx%d) stream on TCP port %u",
		CameraPreview::kWidth, CameraPreview::kHeight, (unsigned int)port);
	return true;
}

bool pollTcpFrame(void)
{
	static uint8_t *tcpStagingBuf = nullptr;
	static size_t tcpStagingCap = 0U;

	if (tcpListenFd < 0 || rgb565Buf == nullptr || rgb565Size == 0U) {
		return false;
	}

	if (tcpStagingCap != rgb565Size) {
		free(tcpStagingBuf);
		tcpStagingBuf = static_cast<uint8_t *>(malloc(rgb565Size));
		tcpStagingCap = (tcpStagingBuf != nullptr) ? rgb565Size : 0U;
		tcpFramePos = 0U;
	}

	if (tcpStagingBuf == nullptr) {
		return false;
	}

	if (tcpClientFd < 0) {
		int conn = accept(tcpListenFd, nullptr, nullptr);
		if (conn < 0) {
			return false;
		}
		int flags = fcntl(conn, F_GETFL, 0);
		if (flags >= 0) {
			fcntl(conn, F_SETFL, flags | O_NONBLOCK);
		}
		tcpClientFd = conn;
		tcpFramePos = 0U;
		LOG_INF("Camera stream client connected");
	}

	bool gotCompleteFrame = false;

	while (true) {
		ssize_t n = recv(tcpClientFd, tcpStagingBuf + tcpFramePos,
				 rgb565Size - tcpFramePos, 0);
		if (n > 0) {
			tcpFramePos += (size_t)n;
			if (tcpFramePos == rgb565Size) {
				memcpy(rgb565Buf, tcpStagingBuf, rgb565Size);
				tcpFramePos = 0U;
				gotCompleteFrame = true;
			}
		} else if (n == 0) {
			close(tcpClientFd);
			tcpClientFd = -1;
			tcpFramePos = 0U;
			LOG_WRN("Camera stream client disconnected");
			break;
		} else {
			if (errno == EAGAIN || errno == EWOULDBLOCK) {
				break;
			}
			if (errno == EINTR) {
				continue;
			}
			close(tcpClientFd);
			tcpClientFd = -1;
			tcpFramePos = 0U;
			LOG_WRN("Camera stream recv failed (%s)", strerror(errno));
			break;
		}
	}

	return gotCompleteFrame;
}

} /* namespace */

CameraPreview &CameraPreview::instance(void)
{
	return cameraPreview;
}

void CameraPreview::setSleep(bool sleep)
{
	ARG_UNUSED(sleep);
}

bool CameraPreview::configureOrientation(void)
{
	return true;
}

void CameraPreview::applyAdjustments(const CameraAdjustments &adjustments)
{
	adjustments_ = adjustments;
}

bool CameraPreview::requeueBuffers(void)
{
	return true;
}

bool CameraPreview::init(void)
{
	if (initialized_) {
		return available_;
	}

	initialized_ = true;
	available_ = false;
	lastFrameTimeUs_ = 0;

	rgb565Size = (size_t)kWidth * (size_t)kHeight * sizeof(uint16_t);
	rgb565Buf = static_cast<uint8_t *>(malloc(rgb565Size));
	if (rgb565Buf == nullptr) {
		LOG_WRN("Unable to allocate %u-byte RGB565 frame buffer",
			(unsigned int)rgb565Size);
		return false;
	}

	const char *devPath = getenv("CAMERA_V4L2_DEV");
	if (devPath == nullptr || devPath[0] == '\0') {
		devPath = kDefaultV4l2Device;
	}

	if (initV4l2(devPath)) {
		LOG_INF("Linux V4L2 camera ready on %s (%ux%u -> %dx%d RGB565)",
			devPath, v4l2Width, v4l2Height, kWidth, kHeight);
	} else if (initTcpStream()) {
		LOG_INF("Linux TCP camera fallback active (%dx%d RGB565)", kWidth, kHeight);
	} else {
		LOG_WRN("No V4L2 device (%s) or TCP stream available", devPath);
		cleanupAll();
		return false;
	}

	img_dsc_.header.w = kWidth;
	img_dsc_.header.h = kHeight;
	img_dsc_.header.cf = LV_COLOR_FORMAT_RGB565;
	img_dsc_.data_size = rgb565Size;
	img_dsc_.data = nullptr;

	adjustments_ = AppSettings::instance().cameraAdjustments();
	available_ = true;
	return true;
}

bool CameraPreview::start(void)
{
	if (!available_) {
		return false;
	}
	if (streaming_) {
		return true;
	}

	if (activeBackend == BackendMode::V4l2) {
		if (v4l2Fd < 0) {
			return false;
		}
		enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		if (xioctl(v4l2Fd, VIDIOC_STREAMON, &type) != 0) {
			LOG_WRN("VIDIOC_STREAMON failed (%s)", strerror(errno));
			return false;
		}
		v4l2Streaming = true;
	}

	streaming_ = true;
	return true;
}

void CameraPreview::stop(void)
{
	streaming_ = false;

	if (activeBackend == BackendMode::V4l2 && v4l2Fd >= 0 && v4l2Streaming) {
		enum v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		if (xioctl(v4l2Fd, VIDIOC_STREAMOFF, &type) != 0) {
			LOG_WRN("VIDIOC_STREAMOFF failed (%s)", strerror(errno));
		}
		v4l2Streaming = false;
	}

	if (tcpClientFd >= 0) {
		close(tcpClientFd);
		tcpClientFd = -1;
	}
	tcpFramePos = 0U;

	if (image_ != nullptr) {
		lv_image_set_src(image_, nullptr);
	}
}

void CameraPreview::process(void)
{
	if (!streaming_ || !available_ || image_ == nullptr || rgb565Buf == nullptr) {
		return;
	}

	int64_t now = k_uptime_get() * 1000;
	if (now - lastFrameTimeUs_ < kMinFrameIntervalUs) {
		return;
	}

	if (activeBackend == BackendMode::V4l2) {
		if (v4l2Fd < 0) {
			return;
		}

		struct v4l2_buffer buf = {};
		buf.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
		buf.memory = V4L2_MEMORY_MMAP;

		if (xioctl(v4l2Fd, VIDIOC_DQBUF, &buf) != 0) {
			if (errno != EAGAIN && errno != EWOULDBLOCK) {
				LOG_WRN("VIDIOC_DQBUF failed (%s)", strerror(errno));
			}
			return;
		}

		if (buf.index < kV4l2BufferCount && v4l2Buffers[buf.index].start != nullptr) {
			yuyvToRgb565Frame(static_cast<const uint8_t *>(v4l2Buffers[buf.index].start),
					  v4l2Width, v4l2Height,
					  reinterpret_cast<uint16_t *>(rgb565Buf),
					  (uint32_t)kWidth, (uint32_t)kHeight);

			img_dsc_.data = rgb565Buf;
			lv_image_set_src(image_, &img_dsc_);
			lastFrameTimeUs_ = now;
		}

		if (xioctl(v4l2Fd, VIDIOC_QBUF, &buf) != 0) {
			LOG_WRN("VIDIOC_QBUF failed (%s)", strerror(errno));
		}
	} else if (activeBackend == BackendMode::TcpRawRgb565) {
		if (pollTcpFrame()) {
			img_dsc_.data = rgb565Buf;
			lv_image_set_src(image_, &img_dsc_);
			lastFrameTimeUs_ = now;
		}
	}
}

void CameraPreview::afterDraw(void)
{
}

void CameraPreview::setImageObject(lv_obj_t *img)
{
	image_ = img;
}