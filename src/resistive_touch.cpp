/*
 * Direct 4-wire resistive touch driver (GPIO + ADC) feeding the Zephyr input
 * subsystem.
 *
 * Wiring (see the board overlay): ADC inputs are Xr and Yd, the other two
 * wires are GPIO only.
 *
 * Every poll does three measurements, all with the unused wires floating:
 *
 *   Z : Xl low, Yu high, read Xr and Yd. Untouched, Xr follows Xl (~0) and Yd
 *       follows Yu (~full scale). Touched, both see the same node, so
 *       z = Yd - Xr collapses. It needs no pull-ups, which the i.MX RT GPIO
 *       driver cannot configure from gpio_pin_configure().
 *   X : Xr high, Xl low, read Yd.
 *   Y : Yu high, Yd low, read Xr.
 *
 * Each ADC read is a burst of samples with outlier rejection. A reading whose
 * samples disagree is dropped, never reported. Contact is debounced on press
 * and release so landing / lift-off transients do not produce clicks.
 */

#include <errno.h>
#include <stdbool.h>
#include <stdint.h>

#include <zephyr/kernel.h>
#include <zephyr/device.h>
#if !defined(CONFIG_BOARD_NATIVE_SIM)
#include <zephyr/drivers/gpio.h>
#include <zephyr/drivers/adc.h>
#include <zephyr/input/input.h>
#endif
#include <zephyr/logging/log.h>
#include <zephyr/spinlock.h>
#include <zephyr/sys/atomic.h>
#include <zephyr/sys/util.h>

#include "resistive_touch.h"

LOG_MODULE_REGISTER(res_touch, LOG_LEVEL_INF);

/* ---- Tunables ---------------------------------------------------------- */

#define POLL_INTERVAL_MS	20
#define THREAD_STACK_SIZE	2048
#define SETTLE_US		200	/* plate settling time after changing the drive */

#define ADC_SAMPLES		7	/* per axis; lowest and highest are dropped */
#define ADC_MAX_SPREAD		48	/* LSB; kept samples further apart are rejected */

/*
 * Contact detection on z = Yd - Xr (12-bit counts, ~4000 untouched).
 * A press needs z below Z_PRESS_MAX, a release is seen above Z_RELEASE_MIN.
 * The gap is hysteresis. The first log line of every touch prints z, use it
 * to tune these for your panel (light touch -> larger z).
 */
#define Z_PRESS_MAX		3300
#define Z_RELEASE_MIN		3700

/*
 * Calibration taps must be firmer than normal touches: a light contact has a
 * high contact resistance and its position reading drifts by hundreds of
 * counts. Samples with z above this limit restart the average.
 */
#define CAPTURE_Z_MAX		2500

#define PRESS_DEBOUNCE		2	/* good polls before a press is reported */
#define RELEASE_DEBOUNCE	2	/* empty polls before a release is reported */

#define CAPTURE_SAMPLES		6	/* good polls averaged per calibration tap */
#define CAPTURE_MAX_JITTER	60	/* raw LSB; larger movement restarts the average */
#define CAL_MAX_ERR_PX		10	/* calibration is rejected above this residual */

#define SMOOTH_FACTOR		0.5f	/* 1.0 = no smoothing */

#if !defined(CONFIG_BOARD_NATIVE_SIM)

/* ---- Hardware ---------------------------------------------------------- */

static const struct gpio_dt_spec xr_gpio = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), xr_gpios);
static const struct gpio_dt_spec yu_gpio = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), yu_gpios);
static const struct gpio_dt_spec xl_gpio = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), xl_gpios);
static const struct gpio_dt_spec yd_gpio = GPIO_DT_SPEC_GET(DT_PATH(zephyr_user), yd_gpios);

static const struct adc_dt_spec xr_adc = ADC_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), xr_adc);
static const struct adc_dt_spec yd_adc = ADC_DT_SPEC_GET_BY_NAME(DT_PATH(zephyr_user), yd_adc);

enum pin_mode {
	PIN_HIZ,
	PIN_LOW,
	PIN_HIGH,
};

static void log_error(const char *what, int err)
{
	static uint32_t count;

	/* The poll runs at 50 Hz, do not flood the console on a permanent fault */
	if ((count++ % 50U) == 0U) {
		LOG_ERR("%s failed (%d)", what, err);
	}
}

static int pin_set(const struct gpio_dt_spec *spec, enum pin_mode mode)
{
	switch (mode) {
	case PIN_LOW:
		return gpio_pin_configure_dt(spec, GPIO_OUTPUT_INACTIVE);
	case PIN_HIGH:
		return gpio_pin_configure_dt(spec, GPIO_OUTPUT_ACTIVE);
	case PIN_HIZ:
	default:
		return gpio_pin_configure_dt(spec, GPIO_INPUT);
	}
}

static int plates(enum pin_mode xr, enum pin_mode yu, enum pin_mode xl, enum pin_mode yd)
{
	int first_error = 0;
	int ret;

	ret = pin_set(&xr_gpio, xr);
	if (ret < 0 && first_error == 0) {
		first_error = ret;
	}
	ret = pin_set(&yu_gpio, yu);
	if (ret < 0 && first_error == 0) {
		first_error = ret;
	}
	ret = pin_set(&xl_gpio, xl);
	if (ret < 0 && first_error == 0) {
		first_error = ret;
	}
	ret = pin_set(&yd_gpio, yd);
	if (ret < 0 && first_error == 0) {
		first_error = ret;
	}

	return first_error;
}

static int adc_sample(const struct adc_dt_spec *spec, int16_t *val)
{
	struct adc_sequence seq = {};

	seq.buffer = val;
	seq.buffer_size = sizeof(*val);

	*val = 0;
	int ret = adc_sequence_init_dt(spec, &seq);
	if (ret < 0) {
		return ret;
	}

	return adc_read_dt(spec, &seq);
}

/*
 * Burst of ADC_SAMPLES readings, lowest and highest discarded, the rest
 * averaged. Returns -EAGAIN when the kept samples are too far apart, which
 * means the contact is moving or bouncing.
 */
static int adc_filtered(const struct adc_dt_spec *spec, int *out)
{
	int16_t s[ADC_SAMPLES];
	int sum = 0;
	int ret;

	for (size_t i = 0; i < ADC_SAMPLES; i++) {
		ret = adc_sample(spec, &s[i]);
		if (ret < 0) {
			return ret;
		}
	}

	for (size_t i = 1; i < ADC_SAMPLES; i++) {
		int16_t key = s[i];
		size_t j = i;

		while (j > 0 && s[j - 1] > key) {
			s[j] = s[j - 1];
			j--;
		}
		s[j] = key;
	}

	if ((s[ADC_SAMPLES - 2] - s[1]) > ADC_MAX_SPREAD) {
		return -EAGAIN;
	}

	for (size_t i = 1; i < ADC_SAMPLES - 1; i++) {
		sum += s[i];
	}
	*out = sum / (int)(ADC_SAMPLES - 2);

	return 0;
}

static int measure_z(int *z)
{
	int16_t xr_val;
	int16_t yd_val;
	int ret;

	ret = plates(PIN_HIZ, PIN_HIGH, PIN_LOW, PIN_HIZ);
	if (ret < 0) {
		return ret;
	}
	k_busy_wait(SETTLE_US);

	ret = adc_sample(&xr_adc, &xr_val);
	if (ret < 0) {
		return ret;
	}
	ret = adc_sample(&yd_adc, &yd_val);
	if (ret < 0) {
		return ret;
	}

	*z = (int)yd_val - (int)xr_val;
	return 0;
}

enum scan_result {
	SCAN_NONE,	/* nobody is touching the panel */
	SCAN_BAD,	/* touched, but the reading is unstable; ignore it */
	SCAN_OK,
};

static enum scan_result touch_scan(int z_limit, int *raw_x, int *raw_y, int *z_out)
{
	enum scan_result result = SCAN_NONE;
	int z_before;
	int z_after;
	int ret;

	ret = measure_z(&z_before);
	if (ret < 0) {
		log_error("Touch pressure read", ret);
		goto out;
	}
	if (z_before >= z_limit) {
		goto out;
	}

	/* X: Xr high, Xl low, Yu floating, read Yd */
	ret = plates(PIN_HIGH, PIN_HIZ, PIN_LOW, PIN_HIZ);
	if (ret < 0) {
		log_error("Touch X drive", ret);
		goto out;
	}
	k_busy_wait(SETTLE_US);
	ret = adc_filtered(&yd_adc, raw_x);
	if (ret == -EAGAIN) {
		result = SCAN_BAD;
		goto out;
	} else if (ret < 0) {
		log_error("Touch X read", ret);
		goto out;
	}

	/* Y: Yu high, Yd low, Xl floating, read Xr */
	ret = plates(PIN_HIZ, PIN_HIGH, PIN_HIZ, PIN_LOW);
	if (ret < 0) {
		log_error("Touch Y drive", ret);
		goto out;
	}
	k_busy_wait(SETTLE_US);
	ret = adc_filtered(&xr_adc, raw_y);
	if (ret == -EAGAIN) {
		result = SCAN_BAD;
		goto out;
	} else if (ret < 0) {
		log_error("Touch Y read", ret);
		goto out;
	}

	/* The finger may have lifted while the axes were read */
	ret = measure_z(&z_after);
	if (ret < 0) {
		log_error("Touch pressure read", ret);
		goto out;
	}
	if (z_after >= z_limit) {
		goto out;
	}

	*z_out = MAX(z_before, z_after);
	result = SCAN_OK;
out:
	(void)plates(PIN_HIZ, PIN_HIZ, PIN_HIZ, PIN_HIZ);
	return result;
}
#endif /* !CONFIG_BOARD_NATIVE_SIM */

#if defined(CONFIG_BOARD_NATIVE_SIM)
#include <zephyr/input/input.h>

static struct k_spinlock sim_cap_lock;
static ResistiveTouch::CaptureCb sim_cap_cb;
static void *sim_cap_user;
static bool sim_cap_armed;
static int16_t sim_last_x;
static int16_t sim_last_y;
static bool sim_pressed;

static void sim_input_cb(struct input_event *evt, void *user_data)
{
	ARG_UNUSED(user_data);

	k_spinlock_key_t key = k_spin_lock(&sim_cap_lock);

	if (evt->type == INPUT_EV_ABS) {
		if (evt->code == INPUT_ABS_X) {
			sim_last_x = (int16_t)evt->value;
		} else if (evt->code == INPUT_ABS_Y) {
			sim_last_y = (int16_t)evt->value;
		}
	} else if (evt->type == INPUT_EV_KEY && evt->code == INPUT_BTN_TOUCH) {
		bool now_pressed = (evt->value != 0);

		if (now_pressed && !sim_pressed && sim_cap_armed) {
			ResistiveTouch::CaptureCb cb = sim_cap_cb;
			void *user = sim_cap_user;
			int16_t x = sim_last_x;
			int16_t y = sim_last_y;

			sim_cap_armed = false;
			sim_cap_cb = NULL;
			sim_cap_user = NULL;
			sim_pressed = now_pressed;
			k_spin_unlock(&sim_cap_lock, key);

			if (cb != NULL) {
				cb(x, y, user);
			}
			return;
		}
		sim_pressed = now_pressed;
	}

	k_spin_unlock(&sim_cap_lock, key);
}

INPUT_CALLBACK_DEFINE(DEVICE_DT_GET(DT_NODELABEL(sdl_touch)), sim_input_cb, NULL);
#endif /* CONFIG_BOARD_NATIVE_SIM */

/* ---- Calibration ------------------------------------------------------- */

/*
 *   sx = tx + ax * (rx - mx) + bx * (ry - my)
 *   sy = ty + ay * (rx - mx) + by * (ry - my)
 */
struct TouchCal {
	float mx, my;
	float tx, ty;
	float ax, bx;
	float ay, by;
};

/*
 * Power-on default, fitted to a five-point calibration of this panel
 * (raw X rises left to right, raw Y rises bottom to top). Calibration is only
 * kept in RAM, so this is what every boot starts with. Replace it with your
 * own numbers from the "Cal ..." log lines if you swap the panel.
 */
static struct TouchCal cal = {
	2070.8f,
	2128.8f,
	239.6f,
	135.6f,
	0.129042f,
	-0.003207f,
	0.000656f,
	-0.089074f,
};
static struct k_spinlock cal_lock;

#if !defined(CONFIG_BOARD_NATIVE_SIM)
static void map_point(int raw_x, int raw_y, float *sx, float *sy)
{
	struct TouchCal c;
	k_spinlock_key_t key = k_spin_lock(&cal_lock);

	c = cal;
	k_spin_unlock(&cal_lock, key);

	float u = (float)raw_x - c.mx;
	float v = (float)raw_y - c.my;

	*sx = c.tx + c.ax * u + c.bx * v;
	*sy = c.ty + c.ay * u + c.by * v;
}
#endif

static double dabs(double v)
{
	return v < 0 ? -v : v;
}

int ResistiveTouch::calibrate(const CalPoint *pts, size_t n, int *maxErrPx)
{
	double mx = 0, my = 0, tx = 0, ty = 0;
	double suu = 0, suv = 0, svv = 0;
	double sux = 0, svx = 0, suy = 0, svy = 0;
	double det;
	double worst = 0;
	struct TouchCal c;
	int err;

	if (pts == NULL || n < 3) {
		return -EINVAL;
	}

	for (size_t i = 0; i < n; i++) {
		mx += pts[i].raw_x;
		my += pts[i].raw_y;
		tx += pts[i].scr_x;
		ty += pts[i].scr_y;
	}
	mx /= n;
	my /= n;
	tx /= n;
	ty /= n;

	/* Centred normal equations: a 2x2 system per output axis */
	for (size_t i = 0; i < n; i++) {
		double u = pts[i].raw_x - mx;
		double v = pts[i].raw_y - my;
		double dx = pts[i].scr_x - tx;
		double dy = pts[i].scr_y - ty;

		suu += u * u;
		suv += u * v;
		svv += v * v;
		sux += u * dx;
		svx += v * dx;
		suy += u * dy;
		svy += v * dy;
	}

	det = suu * svv - suv * suv;
	if (suu <= 0 || svv <= 0 || det < 1e-4 * suu * svv) {
		return -EDOM;
	}

	c.mx = (float)mx;
	c.my = (float)my;
	c.tx = (float)tx;
	c.ty = (float)ty;
	c.ax = (float)((sux * svv - suv * svx) / det);
	c.bx = (float)((suu * svx - suv * sux) / det);
	c.ay = (float)((suy * svv - suv * svy) / det);
	c.by = (float)((suu * svy - suv * suy) / det);

	for (size_t i = 0; i < n; i++) {
		double u = pts[i].raw_x - c.mx;
		double v = pts[i].raw_y - c.my;
		double ex = ((double)c.tx + (double)c.ax * u + (double)c.bx * v) - pts[i].scr_x;
		double ey = ((double)c.ty + (double)c.ay * u + (double)c.by * v) - pts[i].scr_y;

		worst = MAX(worst, MAX(dabs(ex), dabs(ey)));
	}
	err = (int)(worst + 0.5);

	if (maxErrPx != NULL) {
		*maxErrPx = err;
	}
	if (err > CAL_MAX_ERR_PX) {
		return -EBADMSG;
	}

	k_spinlock_key_t key = k_spin_lock(&cal_lock);

	cal = c;
	k_spin_unlock(&cal_lock, key);

	LOG_INF("Calibration applied, max error %d px", err);
	return 0;
}

/* ---- Raw capture (used by the calibration screen) ---------------------- */

#if !defined(CONFIG_BOARD_NATIVE_SIM)
enum cap_mode {
	CAP_NONE,	/* normal operation, events go to LVGL */
	CAP_LIFT,	/* capture requested while touched: wait for the release */
	CAP_SAMPLE,	/* averaging the next tap */
};

static atomic_t cap_req;
static atomic_t cap_cancel;
static ResistiveTouch::CaptureCb cap_cb;
static void *cap_user;

/* Touch thread only from here on */
static enum cap_mode cap_mode;
static int cap_n;
static int cap_sum_x, cap_sum_y;
static int cap_min_x, cap_max_x, cap_min_y, cap_max_y;
#endif

void ResistiveTouch::capture(CaptureCb cb, void *userData)
{
#if !defined(CONFIG_BOARD_NATIVE_SIM)
	cap_cb = cb;
	cap_user = userData;
	atomic_set(&cap_req, 1);
#else
	k_spinlock_key_t key = k_spin_lock(&sim_cap_lock);

	sim_cap_cb = cb;
	sim_cap_user = userData;
	sim_cap_armed = (cb != NULL);
	k_spin_unlock(&sim_cap_lock, key);
#endif
}

void ResistiveTouch::captureCancel(void)
{
#if !defined(CONFIG_BOARD_NATIVE_SIM)
	atomic_set(&cap_cancel, 1);
#else
	k_spinlock_key_t key = k_spin_lock(&sim_cap_lock);

	sim_cap_armed = false;
	sim_cap_cb = NULL;
	sim_cap_user = NULL;
	k_spin_unlock(&sim_cap_lock, key);
#endif
}

#if !defined(CONFIG_BOARD_NATIVE_SIM)

/* ---- Touch state machine ----------------------------------------------- */

enum touch_state {
	STATE_IDLE,
	STATE_DOWN,
};

static enum touch_state state;
static int press_cnt;
static int release_cnt;
static bool reported_down;	/* LVGL currently believes the panel is pressed */
static bool swallow;		/* hide the rest of this touch from LVGL */
static float filt_x, filt_y;
static int last_x, last_y;

static void report_touch(int x, int y)
{
	input_report_abs(NULL, INPUT_ABS_X, x, false, K_FOREVER);
	input_report_abs(NULL, INPUT_ABS_Y, y, false, K_FOREVER);
	input_report_key(NULL, INPUT_BTN_TOUCH, 1, true, K_FOREVER);
	reported_down = true;
}

static void report_release(void)
{
	input_report_key(NULL, INPUT_BTN_TOUCH, 0, true, K_FOREVER);
	reported_down = false;
}

static bool events_enabled(void)
{
	return cap_mode == CAP_NONE && !swallow;
}

/* Raw -> smoothed screen pixel */
static void track(int raw_x, int raw_y, bool first, int *x, int *y)
{
	float sx;
	float sy;

	map_point(raw_x, raw_y, &sx, &sy);
	sx = CLAMP(sx, 0.0f, ResistiveTouch::ScreenW - 1.0f);
	sy = CLAMP(sy, 0.0f, ResistiveTouch::ScreenH - 1.0f);

	if (first) {
		filt_x = sx;
		filt_y = sy;
	} else {
		filt_x += (sx - filt_x) * SMOOTH_FACTOR;
		filt_y += (sy - filt_y) * SMOOTH_FACTOR;
	}

	*x = (int)(filt_x + 0.5f);
	*y = (int)(filt_y + 0.5f);

	/* One pixel of dead band keeps a resting finger from jittering */
	if (!first) {
		int dx = *x - last_x;
		int dy = *y - last_y;

		if (dx < 0) {
			dx = -dx;
		}
		if (dy < 0) {
			dy = -dy;
		}
		if (dx <= 1 && dy <= 1) {
			*x = last_x;
			*y = last_y;
		}
	}
}

static void capture_feed(int raw_x, int raw_y)
{
	bool restart = (cap_n == 0);

	if (!restart &&
	    (MAX(cap_max_x, raw_x) - MIN(cap_min_x, raw_x) > CAPTURE_MAX_JITTER ||
	     MAX(cap_max_y, raw_y) - MIN(cap_min_y, raw_y) > CAPTURE_MAX_JITTER)) {
		restart = true;
	}

	if (restart) {
		cap_n = 0;
		cap_sum_x = 0;
		cap_sum_y = 0;
		cap_min_x = cap_max_x = raw_x;
		cap_min_y = cap_max_y = raw_y;
	} else {
		cap_min_x = MIN(cap_min_x, raw_x);
		cap_max_x = MAX(cap_max_x, raw_x);
		cap_min_y = MIN(cap_min_y, raw_y);
		cap_max_y = MAX(cap_max_y, raw_y);
	}

	cap_sum_x += raw_x;
	cap_sum_y += raw_y;
	cap_n++;

	if (cap_n < CAPTURE_SAMPLES) {
		return;
	}

	ResistiveTouch::CaptureCb cb = cap_cb;
	void *user = cap_user;
	int avg_x = cap_sum_x / cap_n;
	int avg_y = cap_sum_y / cap_n;

	cap_mode = CAP_NONE;
	cap_n = 0;
	swallow = true;	/* the finger is still down, do not click with it */

	LOG_INF("Captured raw=(%d, %d)", avg_x, avg_y);
	if (cb != NULL) {
		cb((int16_t)avg_x, (int16_t)avg_y, user);
	}
}

static void on_press(int raw_x, int raw_y, int z)
{
	int x;
	int y;

	track(raw_x, raw_y, true, &x, &y);
	last_x = x;
	last_y = y;

	LOG_INF("touch down raw=(%d, %d) z=%d -> (%d, %d)%s", raw_x, raw_y, z, x, y,
		(cap_mode != CAP_NONE || swallow) ? " [hidden from LVGL: calibration]" : "");

	if (events_enabled()) {
		report_touch(x, y);
	}
}

static void on_move(int raw_x, int raw_y)
{
	int x;
	int y;

	track(raw_x, raw_y, false, &x, &y);
	if (x == last_x && y == last_y) {
		return;
	}
	last_x = x;
	last_y = y;

	if (events_enabled()) {
		report_touch(x, y);
	}
}

static void on_release(void)
{
	if (reported_down) {
		report_release();
	}
	swallow = false;

	if (cap_mode == CAP_LIFT) {
		cap_mode = CAP_SAMPLE;
		cap_n = 0;
	} else if (cap_mode == CAP_SAMPLE) {
		cap_n = 0;	/* lifted mid-average, start over */
	}
}

static void handle_requests(void)
{
	if (atomic_cas(&cap_cancel, 1, 0)) {
		cap_mode = CAP_NONE;
		cap_n = 0;
		if (state == STATE_DOWN) {
			swallow = true;
		}
	}

	if (atomic_cas(&cap_req, 1, 0)) {
		if (reported_down) {
			report_release();	/* never leave LVGL with a stuck press */
		}
		cap_n = 0;
		cap_mode = (state == STATE_DOWN) ? CAP_LIFT : CAP_SAMPLE;
	}
}

static void touch_poll(void)
{
	int raw_x = 0;
	int raw_y = 0;
	int z = 0;
	enum scan_result r;

	handle_requests();

	r = touch_scan(state == STATE_DOWN ? Z_RELEASE_MIN : Z_PRESS_MAX, &raw_x, &raw_y, &z);

	if (r == SCAN_BAD) {
		return;
	}

	if (r == SCAN_NONE) {
		press_cnt = 0;
		if (state == STATE_DOWN && ++release_cnt >= RELEASE_DEBOUNCE) {
			state = STATE_IDLE;
			release_cnt = 0;
			on_release();
		}
		return;
	}

	release_cnt = 0;

	if (cap_mode == CAP_SAMPLE) {
		if (z < CAPTURE_Z_MAX) {
			capture_feed(raw_x, raw_y);
		} else {
			cap_n = 0;	/* too light, wait for a firmer press */
		}
	}

	if (state == STATE_IDLE) {
		if (++press_cnt < PRESS_DEBOUNCE) {
			return;
		}
		state = STATE_DOWN;
		on_press(raw_x, raw_y, z);
	} else {
		on_move(raw_x, raw_y);
	}
}

/* ---- Thread and init --------------------------------------------------- */

K_THREAD_STACK_DEFINE(touch_thread_stack, THREAD_STACK_SIZE);
static struct k_thread touch_thread;

extern "C" {

static void touch_poll_thread(void *arg1, void *arg2, void *arg3)
{
	ARG_UNUSED(arg1);
	ARG_UNUSED(arg2);
	ARG_UNUSED(arg3);

	while (true) {
		touch_poll();
		k_sleep(K_MSEC(POLL_INTERVAL_MS));
	}
}

static int resistive_touch_init(void)
{
	int ret;

	if (!gpio_is_ready_dt(&xr_gpio) || !gpio_is_ready_dt(&yu_gpio) ||
	    !gpio_is_ready_dt(&xl_gpio) || !gpio_is_ready_dt(&yd_gpio)) {
		LOG_ERR("Touch GPIO device not ready");
		return -ENODEV;
	}

	if (!adc_is_ready_dt(&xr_adc) || !adc_is_ready_dt(&yd_adc)) {
		LOG_ERR("Touch ADC device not ready");
		return -ENODEV;
	}

	ret = adc_channel_setup_dt(&xr_adc);
	if (ret < 0) {
		LOG_ERR("Cannot configure Xr ADC channel (%d)", ret);
		return ret;
	}
	ret = adc_channel_setup_dt(&yd_adc);
	if (ret < 0) {
		LOG_ERR("Cannot configure Yd ADC channel (%d)", ret);
		return ret;
	}
	ret = plates(PIN_HIZ, PIN_HIZ, PIN_HIZ, PIN_HIZ);
	if (ret < 0) {
		LOG_ERR("Cannot initialize touch GPIOs (%d)", ret);
		return ret;
	}

	k_thread_create(&touch_thread, touch_thread_stack,
			K_THREAD_STACK_SIZEOF(touch_thread_stack),
			touch_poll_thread, NULL, NULL, NULL,
			K_PRIO_PREEMPT(1), 0, K_NO_WAIT);
	k_thread_name_set(&touch_thread, "touch");

	LOG_INF("Direct 4-wire resistive touch initialized");
	return 0;
}

} /* extern "C" */

SYS_INIT(resistive_touch_init, APPLICATION, CONFIG_APPLICATION_INIT_PRIORITY);
#endif /* !CONFIG_BOARD_NATIVE_SIM */
