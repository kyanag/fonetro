#include "main_android.hpp"

#include <SDL3/SDL.h>
#include <jni.h>

#include <atomic>

namespace {

std::atomic<int> g_pending_imports{0};
std::atomic<int> g_ime_inset_px{0};

} // namespace

namespace fonetro {

bool android_request_game_import()
{
    auto *env = static_cast<JNIEnv *>(SDL_GetAndroidJNIEnv());
    auto *activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (env == nullptr || activity == nullptr) {
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[import] Android JNI/activity unavailable");
        return false;
    }
    jclass cls = env->GetObjectClass(activity);
    if (cls == nullptr) {
        return false;
    }
    jmethodID method = env->GetMethodID(cls, "requestGameImport", "()V");
    if (method == nullptr) {
        env->DeleteLocalRef(cls);
        SDL_LogError(SDL_LOG_CATEGORY_APPLICATION,
                     "[import] FonetroActivity.requestGameImport() not found");
        return false;
    }
    SDL_LogInfo(SDL_LOG_CATEGORY_APPLICATION, "[import] requesting SAF picker");
    env->CallVoidMethod(activity, method);
    env->DeleteLocalRef(cls);
    if (env->ExceptionCheck()) {
        env->ExceptionDescribe();
        env->ExceptionClear();
        return false;
    }
    return true;
}

void android_report_imported(int count)
{
    if (count > 0) {
        g_pending_imports.fetch_add(count, std::memory_order_relaxed);
    }
}

int android_take_imported_count()
{
    return g_pending_imports.exchange(0, std::memory_order_relaxed);
}

void android_report_ime_inset(int bottom_px)
{
    const int clamped = bottom_px > 0 ? bottom_px : 0;
    const int previous = g_ime_inset_px.exchange(clamped, std::memory_order_relaxed);
    if (previous == clamped || SDL_WasInit(SDL_INIT_EVENTS) == 0) {
        return;
    }
    // Wake SDL_WaitEventTimeout on the UI thread so the library recomputes its
    // safe insets immediately (also tracks the IME slide-in animation).
    static std::atomic<Uint32> event_type{0};
    Uint32 type = event_type.load(std::memory_order_relaxed);
    if (type == 0) {
        type = SDL_RegisterEvents(1);
        if (type == 0 || type == static_cast<Uint32>(-1)) {
            type = SDL_EVENT_USER;
        }
        event_type.store(type, std::memory_order_relaxed);
    }
    SDL_Event event{};
    event.type = type;
    SDL_PushEvent(&event);
}

int android_ime_inset_px()
{
    return g_ime_inset_px.load(std::memory_order_relaxed);
}

} // namespace fonetro

extern "C" JNIEXPORT void JNICALL
Java_com_fonetro_app_FonetroActivity_nativeOnGamesImported(JNIEnv *, jobject, jint count)
{
    fonetro::android_report_imported(static_cast<int>(count));
}

extern "C" JNIEXPORT void JNICALL
Java_com_fonetro_app_FonetroActivity_nativeOnImeInsetsChanged(JNIEnv *, jclass, jint bottom_px)
{
    fonetro::android_report_ime_inset(static_cast<int>(bottom_px));
}
