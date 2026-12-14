#include "native_client.hpp"

#include <android/native_window_jni.h>
#include <jni.h>

#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

JavaVM* g_jvm = nullptr;
std::mutex g_client_mu;
std::unique_ptr<nashdesk::client::NativeClient> g_client;
jobject g_callback_obj = nullptr;

struct JniEnvAttachment {
    JNIEnv* env = nullptr;
    bool attached = false;
    JniEnvAttachment() {
        if (!g_jvm) return;
        if (g_jvm->GetEnv(reinterpret_cast<void**>(&env), JNI_VERSION_1_6) == JNI_EDETACHED) {
            if (g_jvm->AttachCurrentThread(&env, nullptr) == JNI_OK) {
                attached = true;
            }
        }
    }
    ~JniEnvAttachment() {
        if (attached && g_jvm) {
            g_jvm->DetachCurrentThread();
        }
    }
};

std::string jstring_to_std(JNIEnv* env, jstring js) {
    if (!js) return {};
    const char* utf = env->GetStringUTFChars(js, nullptr);
    std::string out(utf ? utf : "");
    if (utf) env->ReleaseStringUTFChars(js, utf);
    return out;
}

} // namespace

extern "C" {

JNIEXPORT jint JNICALL JNI_OnLoad(JavaVM* vm, void*) {
    g_jvm = vm;
    return JNI_VERSION_1_6;
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_setSurface(JNIEnv* env, jobject, jobject surface) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (!g_client) {
        g_client = std::make_unique<nashdesk::client::NativeClient>();
    }
    ANativeWindow* win = surface ? ANativeWindow_fromSurface(env, surface) : nullptr;
    g_client->set_surface(win);
    if (win) {
        ANativeWindow_release(win); // NativeClient::set_surface retains its own reference
    }
}

JNIEXPORT jboolean JNICALL
Java_com_nashdesk_client_NativeBridge_startSession(
    JNIEnv* env,
    jobject,
    jstring hostIp,
    jint controlPort,
    jstring deviceName,
    jstring pinDigits,
    jboolean useToken,
    jbyteArray tokenIdArr,
    jbyteArray tokenSecretArr,
    jobject callbackObj) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (!g_client) {
        g_client = std::make_unique<nashdesk::client::NativeClient>();
    }
    if (g_callback_obj) {
        env->DeleteGlobalRef(g_callback_obj);
        g_callback_obj = nullptr;
    }
    if (callbackObj) {
        g_callback_obj = env->NewGlobalRef(callbackObj);
    }

    nashdesk::client::ConnectConfig cfg{};
    cfg.host_ip = jstring_to_std(env, hostIp);
    cfg.control_port = static_cast<uint16_t>(controlPort);
    cfg.device_name = jstring_to_std(env, deviceName);
    cfg.pin_digits = jstring_to_std(env, pinDigits);
    cfg.use_token = (useToken == JNI_TRUE);

    if (cfg.use_token && tokenIdArr && tokenSecretArr &&
        env->GetArrayLength(tokenIdArr) == static_cast<jsize>(nashdesk::protocol::kTokenIdBytes) &&
        env->GetArrayLength(tokenSecretArr) == static_cast<jsize>(nashdesk::protocol::kKeyBytes)) {
        env->GetByteArrayRegion(
            tokenIdArr, 0, nashdesk::protocol::kTokenIdBytes, reinterpret_cast<jbyte*>(cfg.token_id.data()));
        env->GetByteArrayRegion(
            tokenSecretArr, 0, nashdesk::protocol::kKeyBytes, reinterpret_cast<jbyte*>(cfg.token_secret.data()));
    } else {
        cfg.use_token = false;
    }

    auto on_token = [](
                        std::span<const uint8_t, nashdesk::protocol::kTokenIdBytes> tid,
                        std::span<const uint8_t, nashdesk::protocol::kKeyBytes> tsec) {
        JniEnvAttachment att;
        if (!att.env || !g_callback_obj) return;
        jclass cls = att.env->GetObjectClass(g_callback_obj);
        jmethodID mid = att.env->GetMethodID(cls, "onTokenIssued", "([B[B)V");
        if (mid) {
            jbyteArray jtid = att.env->NewByteArray(static_cast<jsize>(tid.size()));
            jbyteArray jtsec = att.env->NewByteArray(static_cast<jsize>(tsec.size()));
            att.env->SetByteArrayRegion(jtid, 0, static_cast<jsize>(tid.size()), reinterpret_cast<const jbyte*>(tid.data()));
            att.env->SetByteArrayRegion(jtsec, 0, static_cast<jsize>(tsec.size()), reinterpret_cast<const jbyte*>(tsec.data()));
            att.env->CallVoidMethod(g_callback_obj, mid, jtid, jtsec);
            att.env->DeleteLocalRef(jtid);
            att.env->DeleteLocalRef(jtsec);
        }
        att.env->DeleteLocalRef(cls);
    };

    auto on_disconnect = [](const std::string& reason) {
        JniEnvAttachment att;
        if (!att.env || !g_callback_obj) return;
        jclass cls = att.env->GetObjectClass(g_callback_obj);
        jmethodID mid = att.env->GetMethodID(cls, "onDisconnected", "(Ljava/lang/String;)V");
        if (mid) {
            jstring jreason = att.env->NewStringUTF(reason.c_str());
            att.env->CallVoidMethod(g_callback_obj, mid, jreason);
            att.env->DeleteLocalRef(jreason);
        }
        att.env->DeleteLocalRef(cls);
    };

    auto on_clipboard = [](uint8_t format, std::span<const uint8_t> data) {
        JniEnvAttachment att;
        if (!att.env || !g_callback_obj) return;
        jclass cls = att.env->GetObjectClass(g_callback_obj);
        jmethodID mid = att.env->GetMethodID(cls, "onClipboardReceived", "(I[B)V");
        if (mid) {
            jbyteArray jdata = att.env->NewByteArray(static_cast<jsize>(data.size()));
            if (jdata) {
                if (!data.empty()) {
                    att.env->SetByteArrayRegion(
                        jdata, 0, static_cast<jsize>(data.size()), reinterpret_cast<const jbyte*>(data.data()));
                }
                att.env->CallVoidMethod(g_callback_obj, mid, static_cast<jint>(format), jdata);
                att.env->DeleteLocalRef(jdata);
            }
        }
        att.env->DeleteLocalRef(cls);
    };

    return g_client->start(cfg, on_token, on_disconnect, on_clipboard) ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_stopSession(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (g_client) {
        g_client->stop();
    }
    if (g_callback_obj) {
        env->DeleteGlobalRef(g_callback_obj);
        g_callback_obj = nullptr;
    }
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_sendTouchBatch(
    JNIEnv* env,
    jobject,
    jintArray pointerIds,
    jintArray actions,
    jfloatArray normXs,
    jfloatArray normYs,
    jintArray pressures) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (!g_client || !pointerIds || !actions || !normXs || !normYs || !pressures) return;
    const jsize count = std::min<jsize>(
        env->GetArrayLength(pointerIds),
        static_cast<jsize>(nashdesk::protocol::kMaxTouchContacts));
    if (count <= 0) return;

    jint* ids = env->GetIntArrayElements(pointerIds, nullptr);
    jint* acts = env->GetIntArrayElements(actions, nullptr);
    jfloat* xs = env->GetFloatArrayElements(normXs, nullptr);
    jfloat* ys = env->GetFloatArrayElements(normYs, nullptr);
    jint* prs = env->GetIntArrayElements(pressures, nullptr);

    std::vector<nashdesk::protocol::TouchContact> contacts(static_cast<size_t>(count));
    for (jsize i = 0; i < count; ++i) {
        contacts[i].pointer_id = static_cast<uint32_t>(ids[i]);
        contacts[i].action = static_cast<uint8_t>(acts[i]);
        contacts[i].norm_x = xs[i];
        contacts[i].norm_y = ys[i];
        contacts[i].pressure = static_cast<uint16_t>(std::clamp(prs[i], 1, 1024));
    }

    env->ReleaseIntArrayElements(pointerIds, ids, JNI_ABORT);
    env->ReleaseIntArrayElements(actions, acts, JNI_ABORT);
    env->ReleaseFloatArrayElements(normXs, xs, JNI_ABORT);
    env->ReleaseFloatArrayElements(normYs, ys, JNI_ABORT);
    env->ReleaseIntArrayElements(pressures, prs, JNI_ABORT);

    g_client->send_touch_batch(contacts);
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_sendUnicodeText(JNIEnv* env, jobject, jstring text) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (!g_client || !text) return;
    const std::string utf8 = jstring_to_std(env, text);
    if (utf8.empty()) return;
    nashdesk::protocol::KeyEventHeader hdr{};
    hdr.event_type = static_cast<uint8_t>(nashdesk::protocol::KeyEventType::UnicodeText);
    g_client->send_key_event(hdr, utf8);
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_sendVirtualKey(
    JNIEnv*,
    jobject,
    jint vkCode,
    jint modifiers,
    jint eventType) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (!g_client) return;
    nashdesk::protocol::KeyEventHeader hdr{};
    hdr.event_type = static_cast<uint8_t>(eventType);
    hdr.modifiers = static_cast<uint8_t>(modifiers);
    hdr.vk_code = static_cast<uint16_t>(vkCode);
    g_client->send_key_event(hdr, {});
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_sendMouseInput(
    JNIEnv*,
    jobject,
    jint dx,
    jint dy,
    jint wheelDelta,
    jint hwheelDelta,
    jint buttonFlags,
    jint flags) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (!g_client) return;
    nashdesk::protocol::MouseInputPayload mi{};
    mi.dx = static_cast<int16_t>(dx);
    mi.dy = static_cast<int16_t>(dy);
    mi.wheel_delta = static_cast<int16_t>(wheelDelta);
    mi.hwheel_delta = static_cast<int16_t>(hwheelDelta);
    mi.button_flags = static_cast<uint8_t>(buttonFlags);
    mi.flags = static_cast<uint8_t>(flags);
    g_client->send_mouse_input(mi);
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_sendClipboard(
    JNIEnv* env,
    jobject,
    jint format,
    jbyteArray dataArr) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (!g_client || !dataArr) return;
    const jsize len = env->GetArrayLength(dataArr);
    if (len <= 0 || static_cast<size_t>(len) > nashdesk::protocol::kMaxClipboardBytes) return;
    std::vector<uint8_t> buf(static_cast<size_t>(len));
    env->GetByteArrayRegion(dataArr, 0, len, reinterpret_cast<jbyte*>(buf.data()));
    g_client->send_clipboard(static_cast<nashdesk::protocol::ClipboardFormat>(format), buf);
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_setOrientation(
    JNIEnv*,
    jobject,
    jint width,
    jint height,
    jint refreshHz) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (g_client) {
        g_client->set_orientation(
            static_cast<uint16_t>(width),
            static_cast<uint16_t>(height),
            static_cast<uint16_t>(refreshHz));
    }
}

JNIEXPORT void JNICALL
Java_com_nashdesk_client_NativeBridge_setBitrateBps(JNIEnv*, jobject, jint bitrateBps) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    if (g_client) {
        g_client->set_bitrate(static_cast<uint32_t>(bitrateBps));
    }
}

JNIEXPORT jlongArray JNICALL
Java_com_nashdesk_client_NativeBridge_getStatsArray(JNIEnv* env, jobject) {
    std::lock_guard<std::mutex> lock(g_client_mu);
    jlongArray out = env->NewLongArray(9);
    if (!out) return nullptr;
    jlong vals[9]{};
    if (g_client) {
        const auto s = g_client->get_stats();
        vals[0] = s.connected ? 1 : 0;
        vals[1] = s.rx_fps;
        vals[2] = s.decode_fps;
        vals[3] = s.rtt_us;
        vals[4] = s.decode_us;
        vals[5] = s.host_encode_us;
        vals[6] = s.bitrate_bps;
        vals[7] = s.pli_count;
        vals[8] = static_cast<jlong>(s.last_frame_rx_ms);
    }
    env->SetLongArrayRegion(out, 0, 9, vals);
    return out;
}

} // extern "C"
