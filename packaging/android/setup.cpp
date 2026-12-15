// SPDX-License-Identifier: GPL-3.0-or-later
#include "../native/disc.h"
#include "df_ui_extract.h"
#include <jni.h>

namespace fs = std::filesystem;
namespace {
using installer::word;

struct ExtractionProgress {
    JNIEnv *env;
    jobject activity;
    jmethodID method;

    void report(const std::string &step, size_t current, size_t total) const {
        auto text = env->NewStringUTF(step.c_str());
        if (!text) throw std::runtime_error("Cannot allocate progress message");
        env->CallVoidMethod(activity, method, text, jlong(current), jlong(total));
        env->DeleteLocalRef(text);
        if (env->ExceptionCheck()) throw std::runtime_error("Progress callback failed");
    }
};

jintArray game_icon(JNIEnv *env, const fs::path &path) {
    std::ifstream in(path, std::ios::binary);
    in.exceptions(std::ios::badbit | std::ios::failbit);
    auto read = [&](size_t offset, size_t length) {
        std::vector<uint8_t> bytes(length);
        in.seekg(offset);
        in.read(reinterpret_cast<char *>(bytes.data()), length);
        return bytes;
    };
    // Synthetic test discs have a placeholder instead of a P4CK archive.
    if (fs::file_size(path) < 4 || std::memcmp(read(0, 4).data(), "P4CK", 4)) return nullptr;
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
            auto result = env->NewIntArray(pixels.size());
            if (result) env->SetIntArrayRegion(result, 0, pixels.size(), pixels.data());
            return result;
        }
    }
    return nullptr;
}
} // namespace

extern "C" JNIEXPORT jintArray JNICALL
Java_org_dutyfree2000_installer_SetupActivity_extract(JNIEnv *env, jobject activity, jstring directory) {
    auto path = env->GetStringUTFChars(directory, nullptr);
    if (!path) return nullptr;
    try {
        fs::path stage(path);
        env->ReleaseStringUTFChars(directory, path);
        path = nullptr;
        auto method = env->GetMethodID(env->GetObjectClass(activity), "progress", "(Ljava/lang/String;JJ)V");
        if (!method) return nullptr;
        ExtractionProgress progress{env, activity, method};
        auto source = stage / "disc.input";
        auto image = stage / "disc.bin";
        if (chd::Image(source).expand(image)) fs::remove(source);
        else fs::rename(source, image);
        auto version = installer::Disc(image).extract(stage, [&](const std::string &name, unsigned done,
                                                                  unsigned size, uint64_t, uint64_t) {
            progress.report("Extract PAKs " + name, done, size);
        });
        progress.report("Verified " + version, 1, 1);
        return game_icon(env, stage / "PAK" / "asset-MISC.PAK");
    } catch (const std::exception &error) {
        if (path) env->ReleaseStringUTFChars(directory, path);
        if (!env->ExceptionCheck()) env->ThrowNew(env->FindClass("java/io/IOException"), error.what());
        return nullptr;
    }
}
