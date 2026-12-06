/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace platform::media {

// Filled by capture_photo(). `data` holds the encoded image (JPEG or PNG) and
// `mime` says which ("image/jpeg" or "image/png").
struct PhotoResult {
    bool success{false};
    std::vector<uint8_t> data;
    std::string mime{"image/jpeg"};
    int width{0};
    int height{0};
    std::string error;
};

// Filled by record_wav(). `audio` holds the encoded clip (WAV, or OGG/Opus when
// an encoder is available) with `mime`/`filename` describing it.
struct AudioResult {
    bool success{false};
    std::vector<uint8_t> wav;   // kept for compatibility; same bytes as `audio`
    std::vector<uint8_t> audio; // encoded bytes actually sent
    std::string mime{"audio/wav"};
    std::string filename{"recording.wav"};
    int sample_rate{16000};
    int duration_ms{0};
    std::string error;
};

// True when the current build/device can actually capture. Desktop builds
// report false so the UI can show a clear "unsupported in simulator" message
// instead of faking hardware success.
bool camera_supported();
bool microphone_supported();

// Captures a single still frame. Blocking; call from a worker thread.
PhotoResult capture_photo(int timeout_ms);

// Records `duration_ms` of mono PCM audio as a WAV file. Blocking; call from a
// worker thread. Must not be called while playback owns the audio device.
AudioResult record_wav(int duration_ms);

// --- Interactive recording (record -> stop -> review -> send) --------------
// Start a background recording. Returns false if a recording is already active
// or no capture backend is available. `stop_and_get_wav()` blocks until the
// recorder finishes and returns the WAV bytes.
bool start_recording();
bool recording_active();

// Stops the active recording and returns the captured WAV. `recorded_ms`
// receives the actual duration in milliseconds.
AudioResult stop_and_get_wav(int* recorded_ms = nullptr);

// Plays a WAV buffer through the default output. Blocking; call from a worker.
bool play_wav(const std::vector<uint8_t>& wav, std::string& error);

} // namespace platform::media
