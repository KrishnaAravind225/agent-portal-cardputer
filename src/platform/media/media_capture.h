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

// Filled by capture_photo(). `png` holds raw PNG bytes on success.
struct PhotoResult {
    bool success{false};
    std::vector<uint8_t> png;
    int width{0};
    int height{0};
    std::string error;
};

// Filled by record_wav(). `wav` holds a complete RIFF/WAVE file on success.
struct AudioResult {
    bool success{false};
    std::vector<uint8_t> wav;
    int sample_rate{16000};
    int duration_ms{0};
    std::string error;
};

// True when the current build/device can actually capture. Desktop builds
// report false so the UI can show a clear "unsupported in simulator" message
// instead of faking hardware success.
bool camera_supported();
bool microphone_supported();
bool microphone_supported();

// Captures a single still frame as PNG. Blocking; call from a worker thread.
PhotoResult capture_photo(int timeout_ms);

// Records `duration_ms` of mono PCM audio as a WAV file. Blocking; call from a
// worker thread. Must not be called while playback owns the audio device.
AudioResult record_wav(int duration_ms);

} // namespace platform::media
