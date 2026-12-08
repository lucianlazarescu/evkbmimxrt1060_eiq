/*
 * Microphone input for the native_sim build.
 *
 * Provides the same EIQ_Micro* API as eiq_micro.cpp (SAI + EDMA + WM8960 on
 * the board), so audio_load.cpp (rolling window + MFCC) runs unchanged.
 *
 * The audio source is chosen with the SIM_AUDIO environment variable:
 *   unset or "mic"      host microphone, read from `parec` (PulseAudio / WSLg)
 *   "file:<path>"       raw 16 kHz, 16-bit little-endian, mono file, looped
 *                       (a .wav file has its 44-byte header skipped)
 *   "silence"           zeros, paced in real time
 *
 * A Zephyr thread on native_sim must never block in a host system call: that
 * would freeze the whole simulation, including the UI. The pipe is therefore
 * non-blocking and polled with k_msleep().
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include <zephyr/kernel.h>
#include <zephyr/logging/log.h>

#include "eiq_micro.h"

LOG_MODULE_REGISTER(eiq_micro_sim, LOG_LEVEL_INF);

namespace {

constexpr uint32_t kSampleRate = DEMO_AUDIO_SAMPLE_RATE;
constexpr size_t kWavHeaderBytes = 44U;

enum class Source { Mic, File, Silence };

EIQ_Micro_t s_micro;
Source s_source = Source::Mic;
FILE *s_pipe;
FILE *s_file;
long s_dataStart;
int s_pipeFd = -1;
bool s_started;
volatile bool s_stop;
uint16_t s_peak;

void closeSource(void)
{
	if (s_pipe != nullptr) {
		(void)pclose(s_pipe);
		s_pipe = nullptr;
	}
	if (s_file != nullptr) {
		(void)fclose(s_file);
		s_file = nullptr;
	}
	s_pipeFd = -1;
}

void updatePeak(const int16_t *data, size_t count)
{
	uint32_t peak = 0U;

	for (size_t i = 0; i < count; ++i) {
		const int32_t v = data[i];
		const uint32_t m = (uint32_t)((v < 0) ? -v : v);

		if (m > peak) {
			peak = m;
		}
	}
	s_peak = (uint16_t)peak;
}

/* Pace the synthetic sources at real time: one block of N samples takes N/16 ms. */
void paceBlock(size_t sampleCount)
{
	k_msleep((int32_t)((sampleCount * 1000U) / kSampleRate));
}

status_t readMic(uint8_t *out, size_t want)
{
	size_t got = 0U;

	while (got < want) {
		if (s_stop) {
			return kStatus_Fail;
		}

		const ssize_t n = read(s_pipeFd, out + got, want - got);

		if (n > 0) {
			got += (size_t)n;
		} else if (n == 0) {
			LOG_ERR("parec ended (is pulseaudio-utils installed and the "
				"microphone available?)");
			return kStatus_Fail;
		} else if ((errno == EAGAIN) || (errno == EWOULDBLOCK) || (errno == EINTR)) {
			k_msleep(5);
		} else {
			LOG_ERR("Microphone pipe read failed (%d)", errno);
			return kStatus_Fail;
		}
	}
	return kStatus_Success;
}

status_t readFile(uint8_t *out, size_t want)
{
	size_t got = 0U;
	bool justRewound = false;

	while (got < want) {
		const size_t n = fread(out + got, 1U, want - got, s_file);

		got += n;
		if (n > 0U) {
			justRewound = false;
		}
		if (got < want) {
			/* End of file: loop. Two empty reads in a row mean no audio data. */
			if (justRewound) {
				LOG_ERR("Audio file has no samples");
				return kStatus_Fail;
			}
			(void)fseek(s_file, s_dataStart, SEEK_SET);
			justRewound = true;
		}
	}
	return kStatus_Success;
}

} /* namespace */

extern "C" {

EIQ_Micro_t *EIQ_MicroInit(void)
{
	memset(&s_micro, 0, sizeof(s_micro));
	return &s_micro;
}

status_t EIQ_MicroStartCapture(void)
{
	const char *env = getenv("SIM_AUDIO");

	if (s_started) {
		return kStatus_Success;
	}
	s_stop = false;
	s_peak = 0U;

	if ((env == nullptr) || (strcmp(env, "mic") == 0) || (env[0] == '\0')) {
		s_source = Source::Mic;
		s_pipe = popen("parec --format=s16le --rate=16000 --channels=1 --raw "
			       "--latency-msec=40", "r");
		if (s_pipe == nullptr) {
			LOG_ERR("Cannot start parec (%d)", errno);
			return kStatus_Fail;
		}
		s_pipeFd = fileno(s_pipe);
		(void)fcntl(s_pipeFd, F_SETFL, fcntl(s_pipeFd, F_GETFL, 0) | O_NONBLOCK);
		LOG_INF("Simulated microphone: host input through parec");
	} else if (strncmp(env, "file:", 5) == 0) {
		const char *path = env + 5;
		const size_t len = strlen(path);

		s_source = Source::File;
		s_file = fopen(path, "rb");
		if (s_file == nullptr) {
			LOG_ERR("Cannot open audio file %s (%d)", path, errno);
			return kStatus_Fail;
		}
		s_dataStart = ((len > 4U) && (strcmp(path + len - 4U, ".wav") == 0))
				      ? (long)kWavHeaderBytes
				      : 0L;
		(void)fseek(s_file, s_dataStart, SEEK_SET);
		LOG_INF("Simulated microphone: looping %s", path);
	} else if (strcmp(env, "silence") == 0) {
		s_source = Source::Silence;
		LOG_INF("Simulated microphone: silence");
	} else {
		LOG_ERR("Unknown SIM_AUDIO value '%s' (use mic, file:<path> or silence)", env);
		return kStatus_Fail;
	}

	s_started = true;
	return kStatus_Success;
}

void EIQ_MicroStopCapture(void)
{
	s_stop = true;
	closeSource();
	s_started = false;
}

status_t EIQ_MicroRead(int16_t *dstData, size_t sampleCount)
{
	status_t status = kStatus_Success;
	const size_t bytes = sampleCount * sizeof(int16_t);

	if (!s_started || (dstData == nullptr)) {
		return kStatus_Fail;
	}

	switch (s_source) {
	case Source::Mic:
		status = readMic(reinterpret_cast<uint8_t *>(dstData), bytes);
		break;
	case Source::File:
		status = readFile(reinterpret_cast<uint8_t *>(dstData), bytes);
		paceBlock(sampleCount);
		break;
	case Source::Silence:
	default:
		memset(dstData, 0, bytes);
		paceBlock(sampleCount);
		break;
	}

	if (status == kStatus_Success) {
		updatePeak(dstData, sampleCount);
	}
	return status;
}

uint16_t EIQ_MicroGetPeakLevel(void)
{
	return s_peak;
}

} /* extern "C" */