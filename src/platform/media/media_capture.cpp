/*
 * SPDX-FileCopyrightText: 2026 M5Stack Technology CO LTD
 *
 * SPDX-License-Identifier: MIT
 */

#include "media_capture.h"

#include <array>
#include <cstring>
#include <string>
#include <vector>

#if !USE_DESKTOP

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <dirent.h>
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <sys/stat.h>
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

bool camera_supported() {
#if !USE_DESKTOP
    const char* env = std::getenv("APP_CAMERA_DEVICE");
    if (env && env[0] != '\0' && ::access(env, R_OK | W_OK) == 0) {
        return true;
    }
    return ::access("/dev/video0", R_OK | W_OK) == 0 ||
           ::access("/dev/video1", R_OK | W_OK) == 0;
#else
    return false;
#endif
}

bool microphone_supported() {
#if !USE_DESKTOP
    return ::access("/dev/snd", R_OK) == 0;
#else
    return false;
#endif
}

PhotoResult capture_photo(int timeout_ms) {
    PhotoResult result;
#if !USE_DESKTOP

    V4l2Format format;
    if (!open_camera(format, result.error)) {
        return result;
    }

    // Try the camera's native format first, then fall back to RGB24.
    v4l2_format vformat{};
    vformat.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (::ioctl(format.fd, VIDIOC_G_FMT, &vformat) != 0) {
        close_camera(format);
        result.error = "camera format query failed";
        return result;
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
        return result;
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
            return result;
        }
        mappings[i].length = buffer.length;
        mappings[i].address = ::mmap(nullptr, buffer.length, PROT_READ | PROT_WRITE, MAP_SHARED,
                                     format.fd, static_cast<off_t>(buffer.m.offset));
        if (mappings[i].address == MAP_FAILED) {
            close_camera(format);
            result.error = "camera buffer mapping failed";
            return result;
        }
        ::ioctl(format.fd, VIDIOC_QBUF, &buffer);
    }

    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    ::ioctl(format.fd, VIDIOC_STREAMON, &type);

    v4l2_buffer dequeued{};
    dequeued.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    dequeued.memory = V4L2_MEMORY_MMAP;

    const int deadline_tick_ms = 10;
    int waited = 0;
    bool captured = false;
    while (waited < timeout_ms) {
        if (::ioctl(format.fd, VIDIOC_DQBUF, &dequeued) == 0) {
            captured = true;
            break;
        }
        ::usleep(10000); // 10 ms
        waited += deadline_tick_ms;
    }
    (void)deadline_tick_ms;

    if (captured) {
        std::vector<uint8_t> rgba;
        if (frame_to_rgba(format,
                          static_cast<const uint8_t*>(mappings[dequeued.index].address),
                          dequeued.bytesused,
                          rgba,
                          result.error)) {
            if (encode_png(rgba, format.width, format.height, result.png, result.error)) {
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
#endif
    return result;
}

AudioResult record_wav(int duration_ms) {
    AudioResult result;
    (void)duration_ms;
#if !USE_DESKTOP
    // The CM0 audio capture path is owned by miniaudio in the reference
    // pattern. To keep this template dependency-free and safe, report a clear
    // unsupported result until a capture backend is wired in.
    result.error = "audio capture backend not configured on this build";
#else
    result.error = "audio capture is unavailable in the desktop simulator";
#endif
    return result;
}

} // namespace platform::media
