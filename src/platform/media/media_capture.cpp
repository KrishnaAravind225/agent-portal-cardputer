/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "media_capture.h"

#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#if !USE_DESKTOP

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <csignal>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <linux/videodev2.h>

#include <png.h>

#endif

namespace platform::media {
namespace {

#if !USE_DESKTOP

struct V4l2Format {
    int fd{-1};
    std::string path;
    uint32_t width{0};
    uint32_t height{0};
    uint32_t pixel_format{0};
    uint32_t bytes_per_pixel{4};
};

// Converts one packed frame to RGBA. Supports the common camera formats that
// the CM0 pipeline can emit. Returns false for unsupported pixel formats.
bool frame_to_rgba(const V4l2Format& format,
                   const uint8_t* source,
                   std::size_t source_size,
                   std::vector<uint8_t>& rgba,
                   std::string& error) {
    const auto width = static_cast<std::size_t>(format.width);
    const auto height = static_cast<std::size_t>(format.height);
    rgba.resize(width * height * 4U);

    const auto yuv_to_rgba = [](int y, int u, int v, uint8_t& r, uint8_t& g, uint8_t& b) {
        // BT.601 limited-range conversion.
        const int c = y - 16;
        const int d = u - 128;
        const int e = v - 128;
        const int rr = (298 * c + 409 * e + 128) >> 8;
        const int gg = (298 * c - 100 * d - 208 * e + 128) >> 8;
        const int bb = (298 * c + 516 * d + 128) >> 8;
        r = static_cast<uint8_t>(rr < 0 ? 0 : (rr > 255 ? 255 : rr));
        g = static_cast<uint8_t>(gg < 0 ? 0 : (gg > 255 ? 255 : gg));
        b = static_cast<uint8_t>(bb < 0 ? 0 : (bb > 255 ? 255 : bb));
    };

    switch (format.pixel_format) {
        case V4L2_PIX_FMT_YUYV:
        case V4L2_PIX_FMT_YVYU:
        case V4L2_PIX_FMT_UYVY: {
            // 2 bytes per pixel, chroma subsampled horizontally.
            const std::size_t needed = width * height * 2U;
            if (source_size < needed) {
                error = "short YUV frame";
                return false;
            }
            for (std::size_t y = 0; y < height; ++y) {
                for (std::size_t x = 0; x < width; x += 2) {
                    const uint8_t* pair = source + (y * width + x) * 2U;
                    int y0 = 0, y1 = 0, u = 128, v = 128;
                    if (format.pixel_format == V4L2_PIX_FMT_YUYV) {
                        y0 = pair[0]; u = pair[1]; y1 = pair[2]; v = pair[3];
                    }
                    else if (format.pixel_format == V4L2_PIX_FMT_YVYU) {
                        y0 = pair[0]; v = pair[1]; y1 = pair[2]; u = pair[3];
                    }
                    else {
                        // UYVY: U Y0 V Y1
                        u = pair[0]; y0 = pair[1]; v = pair[2]; y1 = pair[3];
                    }
                    uint8_t r, g, b;
                    yuv_to_rgba(y0, u, v, r, g, b);
                    std::size_t index = (y * width + x) * 4U;
                    rgba[index] = r; rgba[index + 1] = g; rgba[index + 2] = b; rgba[index + 3] = 255;
                    if (x + 1 < width) {
                        yuv_to_rgba(y1, u, v, r, g, b);
                        index += 4;
                        rgba[index] = r; rgba[index + 1] = g; rgba[index + 2] = b; rgba[index + 3] = 255;
                    }
                }
            }
            return true;
        }
        case V4L2_PIX_FMT_RGB24: {
            const std::size_t needed = width * height * 3U;
            if (source_size < needed) {
                error = "short RGB frame";
                return false;
            }
            for (std::size_t i = 0; i < width * height; ++i) {
                rgba[i * 4U + 0] = source[i * 3U + 0];
                rgba[i * 4U + 1] = source[i * 3U + 1];
                rgba[i * 4U + 2] = source[i * 3U + 2];
                rgba[i * 4U + 3] = 255;
            }
            return true;
        }
        case V4L2_PIX_FMT_BGR24: {
            const std::size_t needed = width * height * 3U;
            if (source_size < needed) {
                error = "short BGR frame";
                return false;
            }
            for (std::size_t i = 0; i < width * height; ++i) {
                rgba[i * 4U + 0] = source[i * 3U + 2];
                rgba[i * 4U + 1] = source[i * 3U + 1];
                rgba[i * 4U + 2] = source[i * 3U + 0];
                rgba[i * 4U + 3] = 255;
            }
            return true;
        }
        default: {
            char fourcc[8]{};
            std::snprintf(fourcc, sizeof(fourcc), "%08x", format.pixel_format);
            error = std::string("unsupported camera pixel format ") + fourcc;
            return false;
        }
    }
}

bool encode_png(const std::vector<uint8_t>& rgba, uint32_t width, uint32_t height,
                std::vector<uint8_t>& out, std::string& error) {
    png_structp png = png_create_write_struct(PNG_LIBPNG_VER_STRING, nullptr, nullptr, nullptr);
    png_infop info = png ? png_create_info_struct(png) : nullptr;
    if (!png || !info) {
        if (png) {
            png_destroy_write_struct(&png, nullptr);
        }
        error = "PNG encoder unavailable";
        return false;
    }

    png_set_write_fn(png, &out, [](png_structp png_ptr, png_bytep data, png_size_t length) {
        auto* buffer = static_cast<std::vector<uint8_t>*>(png_get_io_ptr(png_ptr));
        buffer->insert(buffer->end(), data, data + length);
    }, nullptr);

    if (setjmp(png_jmpbuf(png))) {
        png_destroy_write_struct(&png, &info);
        error = "PNG encoding failed";
        return false;
    }

    png_set_IHDR(png, info, width, height, 8, PNG_COLOR_TYPE_RGBA,
                 PNG_INTERLACE_NONE, PNG_COMPRESSION_TYPE_DEFAULT, PNG_FILTER_TYPE_DEFAULT);
    png_write_info(png, info);
    for (uint32_t row = 0; row < height; ++row) {
        png_write_row(png,
                      const_cast<png_bytep>(rgba.data() + static_cast<std::size_t>(row) * width * 4U));
    }
    png_write_end(png, nullptr);
    png_destroy_write_struct(&png, &info);
    return true;
}

bool open_camera(V4l2Format& format, std::string& error) {
    const char* env = std::getenv("APP_CAMERA_DEVICE");
    std::vector<std::string> candidates;
    if (env && env[0] != '\0') {
        candidates.emplace_back(env);
    }
    else {
        candidates.emplace_back("/dev/video0");
        candidates.emplace_back("/dev/video1");
    }

    for (const auto& path : candidates) {
        const int fd = ::open(path.c_str(), O_RDWR | O_NONBLOCK | O_CLOEXEC);
        if (fd < 0) {
            continue;
        }
        v4l2_capability capability{};
        if (::ioctl(fd, VIDIOC_QUERYCAP, &capability) == 0 &&
            (capability.device_caps & V4L2_CAP_VIDEO_CAPTURE) != 0) {
            format.fd = fd;
            format.path = path;
            return true;
        }
        ::close(fd);
    }

    error = "no V4L2 capture device found";
    return false;
}

void close_camera(V4l2Format& format) {
    if (format.fd >= 0) {
        ::close(format.fd);
        format.fd = -1;
    }
}

#endif

} // namespace

namespace {

#if !USE_DESKTOP

// Returns true if the named executable exists on PATH.
bool have_program(const char* name) {
    const char* path_env = std::getenv("PATH");
    if (!path_env) {
        return false;
    }
    std::string paths(path_env);
    std::size_t start = 0;
    while (start <= paths.size()) {
        const auto colon = paths.find(':', start);
        const auto dir = paths.substr(start, colon == std::string::npos ? std::string::npos
                                                                        : colon - start);
        if (!dir.empty()) {
            const std::string candidate = dir + "/" + name;
            if (::access(candidate.c_str(), X_OK) == 0) {
                return true;
            }
        }
        if (colon == std::string::npos) {
            break;
        }
        start = colon + 1;
    }
    return false;
}

// Diagnostic logger: appends to /tmp/agent_portal_media.log so device-side
// capture problems can be inspected even though the app has no console.
void media_log(const std::string& message) {
    FILE* f = std::fopen("/tmp/agent_portal_media.log", "a");
    if (!f) {
        return;
    }
    std::fprintf(f, "%s\n", message.c_str());
    std::fclose(f);
}

bool read_file(const std::string& path, std::vector<uint8_t>& out) {
    FILE* file = std::fopen(path.c_str(), "rb");
    if (!file) {
        return false;
    }
    out.clear();
    uint8_t buffer[8192];
    std::size_t got = 0;
    while ((got = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        out.insert(out.end(), buffer, buffer + got);
    }
    std::fclose(file);
    return !out.empty();
}

// Locates a PulseAudio/PipeWire native socket. Prefers the env, then the
// caller's uid runtime dir, then scans /run/user/*/pulse/native so it works
// even if the app runs as a different user (e.g. root via APPLaunch).
std::string find_pulse_socket() {
    const char* pulse = std::getenv("PULSE_SERVER");
    if (pulse && pulse[0] != '\0') {
        return std::string(pulse);
    }
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    if (xdg && xdg[0] != '\0') {
        const std::string candidate = std::string(xdg) + "/pulse/native";
        if (::access(candidate.c_str(), R_OK) == 0) {
            return "unix:" + candidate;
        }
    }
    const std::string own = "/run/user/" + std::to_string(::getuid()) + "/pulse/native";
    if (::access(own.c_str(), R_OK) == 0) {
        return "unix:" + own;
    }
    // Scan other users' runtime dirs.
    if (DIR* dir = ::opendir("/run/user")) {
        while (auto* entry = ::readdir(dir)) {
            if (entry->d_name[0] == '.') {
                continue;
            }
            const std::string candidate =
                std::string("/run/user/") + entry->d_name + "/pulse/native";
            if (::access(candidate.c_str(), R_OK) == 0) {
                ::closedir(dir);
                return "unix:" + candidate;
            }
        }
        ::closedir(dir);
    }
    return {};
}

// Environment prefix that lets parec/paplay/arecord reach the PipeWire or
// PulseAudio server even when the app was launched without a login session
// (APPLaunch/systemd often lack XDG_RUNTIME_DIR).
std::string audio_env_prefix() {
    const char* xdg = std::getenv("XDG_RUNTIME_DIR");
    std::string prefix;

    const std::string runtime = (xdg && xdg[0] != '\0')
                                    ? std::string(xdg)
                                    : ("/run/user/" + std::to_string(::getuid()));
    if (::access(runtime.c_str(), R_OK) == 0) {
        prefix += "XDG_RUNTIME_DIR=" + runtime + " ";
    }

    const std::string socket = find_pulse_socket();
    if (!socket.empty()) {
        prefix += "PULSE_SERVER=" + socket + " ";
    }
    return prefix;
}

// Wraps a command so it runs with the audio environment above.
std::string with_audio_env(const std::string& command) {
    return audio_env_prefix() + command;
}

// Captures a still image through the Raspberry Pi camera CLI (libcamera).
// Writes into out_path; returns true on success. The camera is mounted upside
// down, so rotate 180 (supported by rpicam-still >= 1.x). std::system already
// runs the string via /bin/sh -c, so we build a plain command with the path in
// double quotes (no nested sh -c, which previously broke the quoting).
bool capture_via_cli(const std::string& out_path, std::string& error) {
    if (!have_program("rpicam-still") && !have_program("libcamera-still") &&
        !have_program("rpicam-jpeg")) {
        error = "no rpicam-still/libcamera-still on PATH";
        return false;
    }

    ::unlink(out_path.c_str());

    const std::string q = "\"" + out_path + "\"";
    // Prefer rpicam-still (rotate 180); fall back to libcamera-still, then
    // rpicam-jpeg. Each attempt is a single command; success is judged by the
    // output file.
    static const char* kTools[] = {"rpicam-still", "libcamera-still", "rpicam-jpeg"};
    for (const char* tool : kTools) {
        if (!have_program(tool)) {
            continue;
        }
        const bool is_jpeg = std::string(tool) == "rpicam-jpeg";
        const std::string cmd = std::string(tool) +
                                " -n -t 800 --width 640 --height 480 -q 70" +
                                (is_jpeg ? "" : " --rotation 180") + " -o " + q +
                                " >/dev/null 2>&1";
        std::system(cmd.c_str());
        if (::access(out_path.c_str(), R_OK) == 0) {
            return true;
        }
        // Retry without rotation in case this build rejects the flag.
        if (!is_jpeg) {
            const std::string plain = std::string(tool) +
                                      " -n -t 800 --width 640 --height 480 -q 70 -o " + q +
                                      " >/dev/null 2>&1";
            std::system(plain.c_str());
            if (::access(out_path.c_str(), R_OK) == 0) {
                return true;
            }
        }
    }

    error = "camera produced no image";
    return false;
}

// Records mono 16-bit WAV via ALSA `arecord`. Returns true on success.
bool record_via_cli(const std::string& out_path, int duration_ms, std::string& error) {
    if (!have_program("arecord")) {
        error = "arecord not found on PATH";
        return false;
    }

    const int seconds = duration_ms > 0 ? (duration_ms + 999) / 1000 : 4;
    const std::string quoted = "'" + out_path + "'";
    // Try 16 kHz mono first; fall back to the device default rate.
    std::string command =
        "arecord -q -f S16_LE -r 16000 -c 1 -d " + std::to_string(seconds) + " " + quoted;
    int rc = std::system(command.c_str());
    if (rc != 0 || ::access(out_path.c_str(), R_OK) != 0) {
        command = "arecord -q -f S16_LE -c 1 -d " + std::to_string(seconds) + " " + quoted;
        rc = std::system(command.c_str());
    }
    if (rc != 0 || ::access(out_path.c_str(), R_OK) != 0) {
        error = "arecord failed (no capture device?)";
        return false;
    }
    return true;
}

std::string temp_path(const char* suffix) {
    const char* tmp = std::getenv("TMPDIR");
    std::string dir = (tmp && tmp[0] != '\0') ? tmp : "/tmp";
    return dir + "/agent_portal_" + std::to_string(::getpid()) + suffix;
}

// Wraps raw S16LE mono PCM into a RIFF/WAVE container.
void write_u32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}
void write_u16(std::vector<uint8_t>& out, uint16_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
}

std::vector<uint8_t> pcm_to_wav(const std::vector<uint8_t>& pcm,
                                uint32_t sample_rate, uint16_t channels) {
    const uint32_t byte_rate = sample_rate * channels * 2;
    std::vector<uint8_t> wav;
    wav.reserve(44 + pcm.size());
    const char riff[4] = {'R', 'I', 'F', 'F'};
    wav.insert(wav.end(), riff, riff + 4);
    write_u32(wav, static_cast<uint32_t>(36 + pcm.size()));
    const char wave[4] = {'W', 'A', 'V', 'E'};
    wav.insert(wav.end(), wave, wave + 4);
    const char fmt[4] = {'f', 'm', 't', ' '};
    wav.insert(wav.end(), fmt, fmt + 4);
    write_u32(wav, 16);                    // PCM chunk size
    write_u16(wav, 1);                     // audio format = PCM
    write_u16(wav, channels);
    write_u32(wav, sample_rate);
    write_u32(wav, byte_rate);
    write_u16(wav, static_cast<uint16_t>(channels * 2)); // block align
    write_u16(wav, 16);                    // bits per sample
    const char data[4] = {'d', 'a', 't', 'a'};
    wav.insert(wav.end(), data, data + 4);
    write_u32(wav, static_cast<uint32_t>(pcm.size()));
    wav.insert(wav.end(), pcm.begin(), pcm.end());
    return wav;
}

// Transcodes recorded WAV to WebM/Opus, matching the format the working client
// uses (filename "voice-<ts>.webm", mime "audio/webm;codecs=opus"). The server's
// Whisper step reliably decodes this container; raw WAV/OGG fell back to text.
// Falls back to the original WAV when no encoder is present.
void maybe_compress_audio(AudioResult& result) {
#if !USE_DESKTOP
    if (result.audio.empty()) {
        return;
    }
    const std::string in_path = temp_path("_enc_in.wav");
    const std::string out_path = temp_path("_enc_out.webm");
    if (FILE* f = std::fopen(in_path.c_str(), "wb")) {
        std::fwrite(result.audio.data(), 1, result.audio.size(), f);
        std::fclose(f);
    }
    else {
        return;
    }

    bool ok = false;
    if (have_program("ffmpeg")) {
        // Ogg/Opus in a WebM container, 16 kHz mono — matches MediaRecorder output.
        const std::string cmd = "ffmpeg -y -loglevel error -i \"" + in_path +
                                "\" -c:a libopus -b:a 24k -ar 16000 -ac 1 -f webm \"" +
                                out_path + "\" >/dev/null 2>&1";
        ok = std::system(cmd.c_str()) == 0 && ::access(out_path.c_str(), R_OK) == 0;
    }
    if (!ok && have_program("opusenc")) {
        // opusenc produces Ogg/Opus; still a supported container per the docs.
        const std::string cmd = "opusenc --quiet --bitrate 24 \"" + in_path + "\" \"" +
                                out_path + "\" >/dev/null 2>&1";
        ok = std::system(cmd.c_str()) == 0 && ::access(out_path.c_str(), R_OK) == 0;
    }

    if (ok) {
        std::vector<uint8_t> enc;
        if (read_file(out_path, enc) && !enc.empty() && enc.size() < result.audio.size()) {
            // Detect WebM (EBML 0x1A45DFA3) vs Ogg ("OggS") to pick the right mime.
            const bool is_webm = enc.size() >= 4 && enc[0] == 0x1A && enc[1] == 0x45 &&
                                 enc[2] == 0xDF && enc[3] == 0xA3;
            media_log("audio encoded wav=" + std::to_string(result.audio.size()) +
                      " -> " + (is_webm ? "webm=" : "ogg=") + std::to_string(enc.size()));
            result.audio = std::move(enc);
            result.wav = result.audio;
            if (is_webm) {
                result.mime = "audio/webm;codecs=opus";
                result.filename = "voice.webm";
            }
            else {
                result.mime = "audio/ogg";
                result.filename = "voice.ogg";
            }
        }
    }
    ::unlink(in_path.c_str());
    ::unlink(out_path.c_str());
#endif
}

// Probes candidates and returns a backend token that successfully produced
// audio, e.g. "arecord:<dev>" or "parec". The CardputerZero routes the mic via
// PipeWire/PulseAudio, so parec is tried first.
std::string probe_capture_backend() {
    const std::string probe = temp_path(".probe.wav");

    const auto file_size = [&](const std::string& path) -> long {
        long size = 0;
        if (FILE* f = std::fopen(path.c_str(), "rb")) {
            std::fseek(f, 0, SEEK_END);
            size = std::ftell(f);
            std::fclose(f);
        }
        return size;
    };

    // 1) parec (PulseAudio/PipeWire native) writing a WAV directly.
    if (have_program("parec")) {
        ::unlink(probe.c_str());
        const std::string cmd =
            "timeout 2 parec --format=s16le --rate=16000 --channels=1 "
            "--file-format=wav '" + probe + "' >/dev/null 2>&1";
        media_log("probe parec env=[" + audio_env_prefix() + "]");
        std::system(with_audio_env(cmd).c_str());
        const long size = file_size(probe);
        media_log("probe parec size=" + std::to_string(size));
        ::unlink(probe.c_str());
        if (size > 4000) {
            return "parec";
        }
    }

    // 2) arecord with the specific ALSA card (default/hw:0,0 fail on PipeWire).
    if (have_program("arecord")) {
        for (const char* dev : {"default:CARD=ES8389Audio", "plughw:CARD=ES8389Audio,DEV=0",
                                "pulse", "plughw:0,0", "default"}) {
            ::unlink(probe.c_str());
            const std::string cmd = "timeout 2 arecord -q -D " + std::string(dev) +
                                    " -f S16_LE -r 16000 -c 1 -t wav '" + probe +
                                    "' >/dev/null 2>&1";
            std::system(with_audio_env(cmd).c_str());
            const long size = file_size(probe);
            media_log(std::string("probe arecord ") + dev + " size=" + std::to_string(size));
            ::unlink(probe.c_str());
            if (size > 4000) {
                return std::string("arecord:") + dev;
            }
        }
    }

    return {};
}

#endif

} // namespace

bool camera_supported() {
#if !USE_DESKTOP
    const char* env = std::getenv("APP_CAMERA_DEVICE");
    if (env && env[0] != '\0' && ::access(env, R_OK | W_OK) == 0) {
        return true;
    }
    if (::access("/dev/video0", R_OK | W_OK) == 0 ||
        ::access("/dev/video1", R_OK | W_OK) == 0) {
        return true;
    }
    return have_program("rpicam-still") || have_program("libcamera-still") ||
           have_program("rpicam-jpeg");
#else
    return false;
#endif
}

bool microphone_supported() {
#if !USE_DESKTOP
    // Do NOT require /dev/snd: on PipeWire/PulseAudio the mic is reached through
    // the sound server, not the raw ALSA nodes. Presence of a capture CLI is the
    // real signal; the recorder verifies it actually captures.
    return have_program("parec") || have_program("arecord");
#else
    return false;
#endif
}

// Runs the V4L2 path; returns true on success. On failure `result.error` is set
// so the caller can fall back to the libcamera CLI.
static bool capture_photo_v4l2(int timeout_ms, PhotoResult& result) {
#if USE_DESKTOP
    (void)timeout_ms;
    (void)result;
    return false;
#else
    V4l2Format format;
    if (!open_camera(format, result.error)) {
        return false;
    }

    v4l2_format vformat{};
    vformat.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (::ioctl(format.fd, VIDIOC_G_FMT, &vformat) != 0) {
        close_camera(format);
        result.error = "camera format query failed";
        return false;
    }
    if (vformat.fmt.pix.pixelformat != V4L2_PIX_FMT_YUYV &&
        vformat.fmt.pix.pixelformat != V4L2_PIX_FMT_YVYU &&
        vformat.fmt.pix.pixelformat != V4L2_PIX_FMT_UYVY &&
        vformat.fmt.pix.pixelformat != V4L2_PIX_FMT_RGB24 &&
        vformat.fmt.pix.pixelformat != V4L2_PIX_FMT_BGR24) {
        vformat.fmt.pix.pixelformat = V4L2_PIX_FMT_RGB24;
        ::ioctl(format.fd, VIDIOC_S_FMT, &vformat);
    }
    format.width = vformat.fmt.pix.width;
    format.height = vformat.fmt.pix.height;
    format.pixel_format = vformat.fmt.pix.pixelformat;

    v4l2_requestbuffers request{};
    request.count = 2;
    request.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    request.memory = V4L2_MEMORY_MMAP;
    if (::ioctl(format.fd, VIDIOC_REQBUFS, &request) != 0) {
        close_camera(format);
        result.error = "camera buffer allocation failed";
        return false;
    }

    struct Mapping {
        void* address{nullptr};
        std::size_t length{0};
    };
    std::vector<Mapping> mappings(request.count);

    for (uint32_t i = 0; i < request.count; ++i) {
        v4l2_buffer buffer{};
        buffer.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
        buffer.memory = V4L2_MEMORY_MMAP;
        buffer.index = i;
        if (::ioctl(format.fd, VIDIOC_QUERYBUF, &buffer) != 0) {
            close_camera(format);
            result.error = "camera buffer query failed";
            return false;
        }
        mappings[i].length = buffer.length;
        mappings[i].address = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED,
                                     format.fd, static_cast<off_t>(buffer.m.offset));
        if (mappings[i].address == MAP_FAILED) {
            close_camera(format);
            result.error = "camera buffer mapping failed";
            return false;
        }
        ::ioctl(format.fd, VIDIOC_QBUF, &buffer);
    }

    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ::ioctl(format.fd, VIDIOC_STREAMON, &type);

    v4l2_buffer dequeued{};
    dequeued.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    dequeued.memory = V4L2_MEMORY_MMAP;

    int waited = 0;
    bool captured = false;
    while (waited < timeout_ms) {
        if (::ioctl(format.fd, VIDIOC_DQBUF, &dequeued) == 0) {
            captured = true;
            break;
        }
        ::usleep(10000); // 10 ms
        waited += 10;
    }

    if (captured) {
        std::vector<uint8_t> rgba;
        if (frame_to_rgba(format,
                          static_cast<const uint8_t*>(mappings[dequeued.index].address),
                          dequeued.bytesused,
                          rgba,
                          result.error)) {
            std::vector<uint8_t> png;
            if (encode_png(rgba, format.width, format.height, png, result.error)) {
                result.data = std::move(png);
                result.mime = "image/png";
                result.width = static_cast<int>(format.width);
                result.height = static_cast<int>(format.height);
                result.success = true;
            }
        }
        ::ioctl(format.fd, VIDIOC_QBUF, &dequeued);
    }
    else {
        result.error = "camera capture timed out";
    }

    ::ioctl(format.fd, VIDIOC_STREAMOFF, &type);
    for (const auto& mapping : mappings) {
        if (mapping.address && mapping.address != MAP_FAILED) {
            ::munmap(mapping.address, mapping.length);
        }
    }
    close_camera(format);
    return result.success;
#endif
}

PhotoResult capture_photo(int timeout_ms) {
    PhotoResult result;
#if !USE_DESKTOP
    // 1) Try the V4L2 direct path first (works when /dev/video* exists).
    const char* cam_env = std::getenv("APP_CAMERA_DEVICE");
    const bool has_v4l2 = (cam_env && cam_env[0] != '\0' && ::access(cam_env, R_OK) == 0) ||
                          ::access("/dev/video0", R_OK) == 0 ||
                          ::access("/dev/video1", R_OK) == 0;
    if (has_v4l2 && capture_photo_v4l2(timeout_ms, result)) {
        return result;
    }

    // 2) Fall back to the libcamera/rpicam CLI (the Pi CM0 camera path).
    result = PhotoResult{};
    const std::string jpeg_path = temp_path(".jpg");
    if (!capture_via_cli(jpeg_path, result.error)) {
        ::unlink(jpeg_path.c_str());
        return result;
    }
    if (!read_file(jpeg_path, result.data)) {
        result.error = "could not read captured image";
        ::unlink(jpeg_path.c_str());
        return result;
    }
    ::unlink(jpeg_path.c_str());
    result.mime = "image/jpeg";
    result.success = true;
#endif
    return result;
}

AudioResult record_wav(int duration_ms) {
    AudioResult result;
#if !USE_DESKTOP
    const std::string wav_path = temp_path(".wav");
    if (!record_via_cli(wav_path, duration_ms, result.error)) {
        ::unlink(wav_path.c_str());
        return result;
    }
    if (!read_file(wav_path, result.wav)) {
        result.error = "could not read recorded audio";
        ::unlink(wav_path.c_str());
        return result;
    }
    ::unlink(wav_path.c_str());
    result.duration_ms = duration_ms;
    result.success = true;
#else
    (void)duration_ms;
    result.error = "audio capture is unavailable in the desktop simulator";
#endif
    return result;
}

// --- Interactive recording ---------------------------------------------------

namespace {

struct RecorderState {
    std::thread thread;
    std::atomic<bool> running{false};        // thread holds the mic
    std::atomic<bool> stop_requested{false};
    std::string wav_path;
    std::string backend;                     // e.g. "arecord:pulse" or "parec"
    std::uint64_t started_ms{0};
};

RecorderState& recorder() {
    static RecorderState state;
    return state;
}

#if !USE_DESKTOP
std::uint64_t now_ms() {
    struct timespec ts{};
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return static_cast<std::uint64_t>(ts.tv_sec) * 1000ULL +
           static_cast<std::uint64_t>(ts.tv_nsec) / 1000000ULL;
}
#endif

} // namespace

bool recording_active() {
    return recorder().running.load();
}

bool start_recording() {
#if USE_DESKTOP
    return false;
#else
    RecorderState& state = recorder();
    if (state.running.load()) {
        return false; // already recording
    }
    if (state.thread.joinable()) {
        state.thread.join();
    }
    if (!have_program("arecord") && !have_program("parec")) {
        return false;
    }

    // Prefer parec directly: on this device it is the only working capture path
    // (ALSA devices return 0 bytes under PipeWire), and the short probe was too
    // slow for audio to start. Only probe when parec is unavailable.
    if (state.backend.empty()) {
        if (have_program("parec")) {
            state.backend = "parec";
        }
        else {
            state.backend = probe_capture_backend();
        }
        media_log("start_recording chosen backend=[" + state.backend + "]");
    }
    if (state.backend.empty()) {
        return false; // no working input device
    }

    state.stop_requested.store(false);
    state.wav_path = temp_path(".wav");
    state.started_ms = now_ms();
    state.running.store(true);

    const std::string wav_path = state.wav_path;
    const std::string backend = state.backend;
    state.thread = std::thread([&state, wav_path, backend]() {
        const pid_t pid = ::fork();
        if (pid == 0) {
            // Ensure the child can reach the PipeWire/PulseAudio server even
            // when the app launched without a login session.
            const char* xdg = std::getenv("XDG_RUNTIME_DIR");
            std::string runtime = (xdg && xdg[0] != '\0')
                                      ? std::string(xdg)
                                      : ("/run/user/" + std::to_string(::getuid()));
            if (::access(runtime.c_str(), R_OK) == 0) {
                ::setenv("XDG_RUNTIME_DIR", runtime.c_str(), 1);
            }
            if (!std::getenv("PULSE_SERVER")) {
                const std::string sock = find_pulse_socket();
                if (!sock.empty()) {
                    // Strip a leading "unix:" already present, keep full form.
                    ::setenv("PULSE_SERVER", sock.c_str(), 1);
                }
            }

            if (backend.rfind("arecord:", 0) == 0) {
                const std::string dev = backend.substr(std::string("arecord:").size());
                // No -d: record until SIGINT so the user controls the length.
                ::execlp("arecord", "arecord", "-q", "-D", dev.c_str(), "-f", "S16_LE",
                         "-r", "16000", "-c", "1", "-t", "wav", wav_path.c_str(),
                         static_cast<char*>(nullptr));
            }
            else {
                // Record RAW s16le PCM (no --file-format=wav) so we can build a
                // correct WAV header ourselves regardless of how parec exits.
                ::execlp("parec", "parec", "--format=s16le", "--rate=16000",
                         "--channels=1", "--raw", wav_path.c_str(),
                         static_cast<char*>(nullptr));
            }
            ::_exit(127);
        }
        if (pid < 0) {
            state.running.store(false);
            return;
        }

        while (!state.stop_requested.load()) {
            int status = 0;
            if (::waitpid(pid, &status, WNOHANG) == pid) {
                state.running.store(false);
                media_log("recorder exited on its own, status=" + std::to_string(status));
                return; // recorder exited on its own
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
        }

        // SIGINT lets arecord and parec finalize the WAV header before exit.
        ::kill(pid, SIGINT);
        int status = 0;
        ::waitpid(pid, &status, 0);
        media_log("recorder SIGINT, status=" + std::to_string(status));
        // Give PipeWire/parec a moment to flush the final WAV header to disk.
        std::this_thread::sleep_for(std::chrono::milliseconds(300));
        state.running.store(false);
    });
    return true;
#endif
}

AudioResult stop_and_get_wav(int* recorded_ms) {
    AudioResult result;
#if USE_DESKTOP
    if (recorded_ms) {
        *recorded_ms = 0;
    }
    result.error = "audio capture is unavailable in the desktop simulator";
    return result;
#else
    RecorderState& state = recorder();
    if (recorded_ms) {
        *recorded_ms = static_cast<int>(now_ms() - state.started_ms);
    }
    state.stop_requested.store(true);
    if (state.thread.joinable()) {
        state.thread.join();
    }

    media_log("stop: backend=[" + state.backend + "] elapsed=" +
              std::to_string(recorded_ms ? *recorded_ms : 0) + "ms");

    std::vector<uint8_t> raw;
    if (!read_file(state.wav_path, raw) || raw.size() < 1600) {
        // Too little data: recorder never really captured. Clear the backend so
        // the next attempt re-probes.
        state.backend.clear();
        result.success = false;
        result.error = "no audio captured - microphone device unavailable";
        media_log("stop: FAILED too little data (" + std::to_string(raw.size()) + " bytes)");
        ::unlink(state.wav_path.c_str());
        return result;
    }
    media_log("stop: captured bytes=" + std::to_string(raw.size()));

    // parec records RAW s16le PCM; wrap it. arecord writes a WAV directly.
    const bool already_wav = raw.size() >= 12 && raw[0] == 'R' && raw[1] == 'I' &&
                             raw[2] == 'F' && raw[3] == 'F';
    if (already_wav) {
        result.wav = std::move(raw);
    }
    else {
        result.wav = pcm_to_wav(raw, 16000, 1);
    }
    result.audio = result.wav;
    result.mime = "audio/wav";
    result.filename = "recording.wav";
    // Shrink to OGG/Opus when possible so the WebSocket frame stays small.
    maybe_compress_audio(result);
    ::unlink(state.wav_path.c_str());
    result.success = true;
    result.duration_ms = recorded_ms ? *recorded_ms : 0;
    return result;
#endif
}

bool play_wav(const std::vector<uint8_t>& wav, std::string& error) {
#if USE_DESKTOP
    (void)wav;
    error = "audio playback is unavailable in the desktop simulator";
    return false;
#else
    if (wav.empty()) {
        error = "no audio to play";
        return false;
    }
    const std::string wav_path = temp_path("_play.wav");
    FILE* file = std::fopen(wav_path.c_str(), "wb");
    if (!file) {
        error = "could not write temp audio file";
        return false;
    }
    std::fwrite(wav.data(), 1, wav.size(), file);
    std::fclose(file);

    // Prefer paplay (PulseAudio/PipeWire - aplay fails with "error 524" on this
    // device). Try paplay, then pw-play, then aplay with an explicit format.
    const std::string q = "'" + wav_path + "'";
    std::vector<std::string> commands;
    if (have_program("paplay")) {
        commands.push_back("paplay " + q);
    }
    if (have_program("pw-play")) {
        commands.push_back("pw-play " + q);
    }
    if (have_program("aplay")) {
        commands.push_back("aplay -q -f S16_LE -r 16000 -c 1 " + q);
    }
    if (commands.empty()) {
        ::unlink(wav_path.c_str());
        error = "no audio player (paplay/pw-play/aplay) found";
        return false;
    }

    int rc = 1;
    for (const auto& command : commands) {
        rc = std::system(with_audio_env(command).c_str());
        if (rc == 0) {
            break;
        }
    }
    ::unlink(wav_path.c_str());
    if (rc != 0) {
        error = "audio playback failed";
        return false;
    }
    return true;
#endif
}

} // namespace platform::media
