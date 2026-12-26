// SPDX-License-Identifier: GPL-2.0-or-later
#include "android_touch.hpp"

#include <SDL3/SDL.h>
#include <SDL3/SDL_system.h>

#include <jni.h>

#include <atomic>

namespace aljibaxc::core::android {
namespace {
// Written by the UI thread (TouchControls.nativeSetButtons), read by the game's.
std::atomic<std::uint32_t> g_touch_buttons{0};
} // namespace

std::uint32_t touch_buttons() { return g_touch_buttons.load(std::memory_order_relaxed); }

void set_touch_controls(int mode, int vibration, int size, bool preview) {
    auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    if (env == nullptr) return;
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (activity == nullptr) return;
    // The activity's own class: a thread the JVM did not start cannot find
    // app classes by name (as android_jni.cpp does).
    jclass type = env->GetObjectClass(activity);
    env->DeleteLocalRef(activity);
    if (type == nullptr) return;
    jmethodID id = env->GetStaticMethodID(type, "setTouchControls", "(IIIZ)V");
    if (id != nullptr)
        env->CallStaticVoidMethod(type, id, static_cast<jint>(mode), static_cast<jint>(vibration), static_cast<jint>(size),
                                  static_cast<jboolean>(preview));
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(type);
}

void set_test_label(const std::string &text) {
    auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    if (env == nullptr) return;
    auto activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (activity == nullptr) return;
    jclass type = env->GetObjectClass(activity);
    env->DeleteLocalRef(activity);
    if (type == nullptr) return;
    jmethodID id = env->GetStaticMethodID(type, "setTestLabel", "(Ljava/lang/String;)V");
    if (id != nullptr) {
        if (jstring label = env->NewStringUTF(text.c_str())) {
            env->CallStaticVoidMethod(type, id, label);
            env->DeleteLocalRef(label);
        }
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(type);
}

} // namespace aljibaxc::core::android

// TouchControls.nativeSetButtons(int) (Kotlin: a static method of the object's class).
extern "C" JNIEXPORT void JNICALL Java_io_github_greenstrangerjr_aljibaxc_TouchControls_nativeSetButtons(
    JNIEnv *, jclass, jint buttons) {
    aljibaxc::core::android::g_touch_buttons.store(static_cast<std::uint32_t>(buttons), std::memory_order_relaxed);
}
