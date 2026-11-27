// Peanuts Native: the companion page's JNI (dev.peanuts.Bridge), built into libnxlaunch_<title ID>.so beside nxlaunch.c (android/app/src/main/cpp/CMakeLists.txt).
// The host's entry points are weak, as the launcher interface's are: a host without Peanuts gives an empty snapshot and no page.
#include <jni.h>
#include <stddef.h>

#pragma weak nxhost_peanuts_snapshot
size_t nxhost_peanuts_snapshot(char *out, size_t n);
#pragma weak nxhost_peanuts_frame_size
void nxhost_peanuts_frame_size(int *w, int *h);
#pragma weak nxhost_peanuts_frame
int nxhost_peanuts_frame(void *out_rgba, int w, int h);
#pragma weak nxhost_peanuts_frame_again
void nxhost_peanuts_frame_again(void);
#pragma weak nxhost_peanuts_touch
void nxhost_peanuts_touch(int id, float x, float y, int down);
#pragma weak nxhost_peanuts_panel
void nxhost_peanuts_panel(int w, int h);
#pragma weak nxhost_peanuts_present
void nxhost_peanuts_present(int shown);
#pragma weak nxhost_peanuts_rt_state
int nxhost_peanuts_rt_state(void);
#pragma weak nxhost_peanuts_haptic
int nxhost_peanuts_haptic(float *amplitude, int *ms, int *respect_system, int *kind);

JNIEXPORT jstring JNICALL Java_dev_peanuts_Bridge_snapshot(JNIEnv *env, jclass cls) {
    (void)cls;
    char buf[8192] = "";
    if (nxhost_peanuts_snapshot) nxhost_peanuts_snapshot(buf, sizeof buf);
    return (*env)->NewStringUTF(env, buf);
}

// The page's size as w << 16 | h (0 = no page)
JNIEXPORT jint JNICALL Java_dev_peanuts_Bridge_frameSize(JNIEnv *env, jclass cls) {
    (void)env; (void)cls;
    int w = 0, h = 0;
    if (nxhost_peanuts_frame_size) nxhost_peanuts_frame_size(&w, &h);
    return w > 0 && h > 0 && w < 65536 && h < 65536 ? (w << 16) | h : 0;
}

// The newest frame into a direct ByteBuffer of at least w*h*4 bytes: true when a new frame was written
JNIEXPORT jboolean JNICALL Java_dev_peanuts_Bridge_frame(JNIEnv *env, jclass cls, jobject buffer, jint w, jint h) {
    (void)cls;
    void *p = (*env)->GetDirectBufferAddress(env, buffer);
    jlong cap = (*env)->GetDirectBufferCapacity(env, buffer);
    if (!p || cap < (jlong)w * h * 4 || !nxhost_peanuts_frame) return JNI_FALSE;
    return nxhost_peanuts_frame(p, w, h) ? JNI_TRUE : JNI_FALSE;
}

// The next frame() hands out the frame there is, changed or not (a page window made again: peanuts.h)
JNIEXPORT void JNICALL Java_dev_peanuts_Bridge_frameAgain(JNIEnv *env, jclass cls) {
    (void)env; (void)cls;
    if (nxhost_peanuts_frame_again) nxhost_peanuts_frame_again();
}

JNIEXPORT void JNICALL Java_dev_peanuts_Bridge_touch(JNIEnv *env, jclass cls, jint id, jfloat x, jfloat y, jboolean down) {
    (void)env; (void)cls;
    if (nxhost_peanuts_touch) nxhost_peanuts_touch(id, x, y, down ? 1 : 0);
}

// The page view's size in pixels (CompanionPresentation, when the view is laid out): the runtime's panel; touches are in these pixels from then on (peanuts.h)
JNIEXPORT void JNICALL Java_dev_peanuts_Bridge_panel(JNIEnv *env, jclass cls, jint w, jint h) {
    (void)env; (void)cls;
    if (nxhost_peanuts_panel) nxhost_peanuts_panel(w, h);
}

// The page's window is shown or gone (CompanionPresentation.onStart / onStop): the runtime's presence, and the release of held fingers when it goes (peanuts.h)
JNIEXPORT void JNICALL Java_dev_peanuts_Bridge_present(JNIEnv *env, jclass cls, jboolean shown) {
    (void)env; (void)cls;
    if (nxhost_peanuts_present) nxhost_peanuts_present(shown ? 1 : 0);
}

// 0 pending, 1 a companion package loaded (the page matters), 2 none for this title, 3 found but refused (see peanuts.h)
JNIEXPORT jint JNICALL Java_dev_peanuts_Bridge_rtState(JNIEnv *env, jclass cls) {
    (void)env; (void)cls;
    return nxhost_peanuts_rt_state ? nxhost_peanuts_rt_state() : 0;
}

// One pending haptic pulse packed as kind(4 bits) << 25 | respect_system << 24 | amplitude(8 bits, 1..255) << 16 | ms(16 bits, 1..65535); 0 when there is
// none to play. kind is Core::Mods::HapticKind (0 Tap .. 8 Swipe, see peanuts.h) so the Java side can pick a different device effect for e.g. Hold/Refused.
JNIEXPORT jint JNICALL Java_dev_peanuts_Bridge_haptic(JNIEnv *env, jclass cls) {
    (void)env; (void)cls;
    float amp = 0; int ms = 0, respect = 0, kind = 0;
    if (!nxhost_peanuts_haptic || !nxhost_peanuts_haptic(&amp, &ms, &respect, &kind)) return 0;
    int amp8 = (int)(amp * 255.0f + 0.5f); if (amp8 < 1) amp8 = 1; if (amp8 > 255) amp8 = 255;
    if (ms < 1) ms = 1; if (ms > 65535) ms = 65535;
    if (kind < 0) kind = 0; if (kind > 15) kind = 15;
    return (kind << 25) | (respect ? (1 << 24) : 0) | (amp8 << 16) | ms;
}

// ---- PEANUTS: Amiibo & Live Clock Offset JNI ----
#include <stdint.h>

#pragma weak nxhost_peanuts_time_offset_set
void nxhost_peanuts_time_offset_set(int64_t offset_sec);
#pragma weak nxhost_peanuts_time_offset_get
int64_t nxhost_peanuts_time_offset_get(void);
#pragma weak nxhost_peanuts_amiibo_set_keys
int nxhost_peanuts_amiibo_set_keys(const uint8_t *keys, int len);
#pragma weak nxhost_peanuts_amiibo_place
int nxhost_peanuts_amiibo_place(const uint8_t *bin, int len, const char *path);
#pragma weak nxhost_peanuts_amiibo_remove
void nxhost_peanuts_amiibo_remove(void);
#pragma weak nxhost_peanuts_amiibo_set_auto_remove
void nxhost_peanuts_amiibo_set_auto_remove(int enabled);
#pragma weak nxhost_peanuts_amiibo_status
int nxhost_peanuts_amiibo_status(char *out, int out_cap);
#pragma weak nxhost_peanuts_amiibo_take_dirty
int nxhost_peanuts_amiibo_take_dirty(uint8_t *out540, int cap, char *path_out, int path_cap);

JNIEXPORT void JNICALL Java_dev_peanuts_Bridge_timeOffsetSet(JNIEnv *env, jclass cls, jlong offsetSec) {
    (void)env; (void)cls; if (nxhost_peanuts_time_offset_set) nxhost_peanuts_time_offset_set((int64_t)offsetSec);
}
JNIEXPORT jlong JNICALL Java_dev_peanuts_Bridge_timeOffsetGet(JNIEnv *env, jclass cls) {
    (void)env; (void)cls; return nxhost_peanuts_time_offset_get ? (jlong)nxhost_peanuts_time_offset_get() : 0;
}
JNIEXPORT jboolean JNICALL Java_dev_peanuts_Bridge_amiiboSetKeys(JNIEnv *env, jclass cls, jbyteArray keys) {
    (void)cls; if (!keys || !nxhost_peanuts_amiibo_set_keys) return JNI_FALSE;
    jsize n = (*env)->GetArrayLength(env, keys); jbyte *p = (*env)->GetByteArrayElements(env, keys, NULL);
    int ok = p ? nxhost_peanuts_amiibo_set_keys((const uint8_t *)p, (int)n) : 0;
    if (p) (*env)->ReleaseByteArrayElements(env, keys, p, JNI_ABORT);
    return ok ? JNI_TRUE : JNI_FALSE;
}
JNIEXPORT jint JNICALL Java_dev_peanuts_Bridge_amiiboPlace(JNIEnv *env, jclass cls, jbyteArray bin, jstring path) {
    (void)cls; if (!bin || !nxhost_peanuts_amiibo_place) return -99;
    jsize n = (*env)->GetArrayLength(env, bin); jbyte *p = (*env)->GetByteArrayElements(env, bin, NULL);
    const char *cpath = path ? (*env)->GetStringUTFChars(env, path, NULL) : NULL;
    int r = p ? nxhost_peanuts_amiibo_place((const uint8_t *)p, (int)n, cpath) : -98;
    if (cpath) (*env)->ReleaseStringUTFChars(env, path, cpath);
    if (p) (*env)->ReleaseByteArrayElements(env, bin, p, JNI_ABORT);
    return r;
}
JNIEXPORT void JNICALL Java_dev_peanuts_Bridge_amiiboRemove(JNIEnv *env, jclass cls) {
    (void)env; (void)cls; if (nxhost_peanuts_amiibo_remove) nxhost_peanuts_amiibo_remove();
}
JNIEXPORT void JNICALL Java_dev_peanuts_Bridge_amiiboSetAutoRemove(JNIEnv *env, jclass cls, jboolean enabled) {
    (void)env; (void)cls; if (nxhost_peanuts_amiibo_set_auto_remove) nxhost_peanuts_amiibo_set_auto_remove(enabled ? 1 : 0);
}
JNIEXPORT jstring JNICALL Java_dev_peanuts_Bridge_amiiboStatus(JNIEnv *env, jclass cls) {
    (void)cls; char buf[2048] = ""; if (nxhost_peanuts_amiibo_status) nxhost_peanuts_amiibo_status(buf, sizeof buf);
    return (*env)->NewStringUTF(env, buf);
}
JNIEXPORT jbyteArray JNICALL Java_dev_peanuts_Bridge_amiiboTakeDirty(JNIEnv *env, jclass cls, jobjectArray pathOut) {
    (void)cls; if (!nxhost_peanuts_amiibo_take_dirty) return NULL;
    uint8_t raw[540]; char pbuf[1024] = "";
    int n = nxhost_peanuts_amiibo_take_dirty(raw, sizeof raw, pbuf, sizeof pbuf);
    if (n <= 0) return NULL;
    if (pathOut && (*env)->GetArrayLength(env, pathOut) >= 1) (*env)->SetObjectArrayElement(env, pathOut, 0, (*env)->NewStringUTF(env, pbuf));
    jbyteArray arr = (*env)->NewByteArray(env, n);
    if (arr) (*env)->SetByteArrayRegion(env, arr, 0, n, (const jbyte *)raw);
    return arr;
}
