// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/disc.h"
#include "df_ui_extract.h"
#include <jni.h>

namespace fs = std::filesystem;
namespace {
using installer::word;

fs::path path_of(JNIEnv *env, jstring value) {
    auto raw = env->GetStringUTFChars(value, nullptr);
    if (!raw) throw std::runtime_error("Cannot read media path.");
    fs::path result(raw);
    env->ReleaseStringUTFChars(value, raw);
    return result;
}

std::vector<jint> game_icon(const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    auto read = [&](size_t offset, size_t length) {
        std::vector<uint8_t> bytes(length);
        in.seekg(offset);
        in.read(reinterpret_cast<char *>(bytes.data()), length);
        return bytes;
    };
    // Synthetic test discs have a placeholder instead of a P4CK archive.
    if (fs::file_size(path) < 4 || std::memcmp(read(0, 4).data(), "P4CK", 4)) return {};
    auto textures = df::extract_pack_textures(read, fs::file_size(path));
    for (auto name : {"textures/misc/bag_spaceways.qpm", "textures/misc/bag_icon.qpm"}) {
        for (auto &[key, bytes] : textures) {
            if (key != name) continue;
            auto data = reinterpret_cast<const char *>(bytes.data());
            unsigned w = word(data), h = word(data + 4), colors = word(data + 12);
            std::vector<jint> pixels(2 + w * h);
            pixels[0] = w;
            pixels[1] = h;
            for (unsigned i = 0; i < w * h; ++i) {
                auto index = colors ? bytes[16 + 4 * colors + i] : i;
                auto p = bytes.data() + 16 + index * 4;
                pixels[i + 2] = (unsigned(p[3]) << 24) | (p[0] << 16) | (p[1] << 8) | p[2];
            }
            return pixels;
        }
    }
    return {};
}
// Shimmy asks for the icon on the same worker immediately after extraction.
thread_local std::vector<jint> icon_pixels;
} // namespace

extern "C" JNIEXPORT jboolean JNICALL
Java_io_shimmy_installer_ShimmyNativeExtractor_nativeValidateMedia(JNIEnv *env, jclass, jstring file,
                                                                 jobjectArray meta) {
    try {
        auto path = path_of(env, file);
        chd::Image image(path);
        auto disc = image.prepare() ? installer::Disc(image).identify() : installer::Disc(path).identify();
        env->SetObjectArrayElement(meta, 0, env->NewStringUTF(disc.version.key));
        env->SetObjectArrayElement(meta, 1, env->NewStringUTF(disc.version.name));
        return JNI_TRUE;
    } catch (const std::exception &e) {
        if (!env->ExceptionCheck()) env->SetObjectArrayElement(meta, 2, env->NewStringUTF(e.what()));
        return JNI_FALSE;
    }
}

extern "C" JNIEXPORT jstring JNICALL
Java_io_shimmy_installer_ShimmyNativeExtractor_nativeExtractMedia(JNIEnv *env, jclass, jstring file,
        jstring directory, jstring expected, jobject listener) {
    try {
        icon_pixels.clear();
        auto source = path_of(env, file);
        auto stage = path_of(env, directory) / "edition";
        fs::create_directory(stage);
        auto image = stage / "disc.bin";
        if (!chd::Image(source).expand(image)) fs::copy_file(source, image);
        auto method = listener ? env->GetMethodID(env->GetObjectClass(listener), "onProgress",
                                                   "(ILjava/lang/String;)V") : nullptr;
        if (listener && !method) return {};
        auto version = installer::Disc(image).extract(stage, [&](const std::string &name, unsigned,
                                                                unsigned, uint64_t done, uint64_t total) {
            if (!listener) return;
            auto text = env->NewStringUTF(name.c_str());
            env->CallVoidMethod(listener, method, jint(100 * done / total), text);
            env->DeleteLocalRef(text);
            if (env->ExceptionCheck()) throw std::runtime_error("Progress callback failed.");
        });
        if (version != path_of(env, expected).string())
            throw std::runtime_error("Disc edition changed. Select the disc again.");
        icon_pixels = game_icon(stage / "PAK" / "asset-MISC.PAK");
        // The game reads PAK sectors from disc.bin.
        fs::remove_all(stage / "PAK");
        return {};
    } catch (const std::exception &e) {
        return env->ExceptionCheck() ? nullptr : env->NewStringUTF(e.what());
    }
}

extern "C" JNIEXPORT jbyteArray JNICALL
Java_io_shimmy_installer_ShimmyNativeExtractor_nativeExtractIconPng(JNIEnv *env, jclass, jstring) {
    if (icon_pixels.empty()) return {};
    auto activity = env->FindClass("org/dutyfree2000/installer/SetupActivity");
    if (!activity) return {};
    auto encode = env->GetStaticMethodID(activity, "icon", "([I)[B");
    if (!encode) return {};
    auto pixels = env->NewIntArray(icon_pixels.size());
    if (!pixels) return {};
    env->SetIntArrayRegion(pixels, 0, icon_pixels.size(), icon_pixels.data());
    icon_pixels.clear();
    return static_cast<jbyteArray>(env->CallStaticObjectMethod(activity, encode, pixels));
}
