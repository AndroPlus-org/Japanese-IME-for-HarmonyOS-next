// 分野別の追加辞書 (Windows・Linux 版と同じ desktop/core の field_words.h・field_feed.h) の JNI。jni.cpp の終わりで読み込む
#include "../../../../../desktop/core/field_feed.h"

namespace {
AAsset* g_field_asset = nullptr;      // 表。アプリが終わるまで開いておく
shunti::FieldWords g_field_words;
shunti::FieldFeed g_field_feed;       // 変換と同じスレッドだけで使う
const Handle* g_field_owner = nullptr;   // 語を入れたエンジン (モデルを替えると別のものになる)
}  // namespace

// 表を開く (2 回目からは何もしない)。エンジンを開くスレッドで呼ぶ
extern "C" JNIEXPORT void JNICALL Java_com_shunti_japaneseime_Engine_nativeFieldOpen(JNIEnv* env, jclass, jobject am) {
    if (g_field_asset) return;
    AAsset* a = AAssetManager_open(AAssetManager_fromJava(env, am), "field_words.tsv", AASSET_MODE_BUFFER);
    const void* p = a ? AAsset_getBuffer(a) : nullptr;
    if (p) {
        g_field_asset = a;
        g_field_words.attach(static_cast<const char*>(p), size_t(AAsset_getLength(a)));
    } else if (a) AAsset_close(a);
}

// nativeUserClear の後に呼ぶ (追加辞書の語も網から消えている)
extern "C" JNIEXPORT void JNICALL Java_com_shunti_japaneseime_Engine_nativeFieldCleared(JNIEnv*, jclass) { g_field_feed.cleared(); }

// kana に読みが出てくる語を網に入れる。mask = 使う分野の印。nativeConvert と同じスレッドで、その直前に呼ぶ
extern "C" JNIEXPORT void JNICALL Java_com_shunti_japaneseime_Engine_nativeFieldFeed(JNIEnv* env, jclass, jlong p, jstring kana, jint mask) {
    auto* h = reinterpret_cast<Handle*>(p);
    if (!h) return;
    if (h != g_field_owner) g_field_feed.cleared();
    g_field_owner = h;
    const JStr k(env, kana);
    g_field_feed.feed(h->e, g_field_words, unsigned(mask), std::u16string(reinterpret_cast<const char16_t*>(k.p), size_t(k.n)));
}

// 予測: 読みが prefix で始まる語を、読みの短い順に。next = 次に来るかな (空なら絞らない)。表を読むだけなので、どのスレッドからでもよい
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_shunti_japaneseime_Engine_nativeFieldComplete(JNIEnv* env, jclass, jstring prefix, jstring next, jint mask, jint max) {
    const JStr a(env, prefix), b(env, next);
    std::vector<std::u16string> kana;
    for (int i = 0; i < b.n; i++) kana.emplace_back(1, char16_t(b.p[i]));
    const auto words = g_field_words.completions(std::u16string(reinterpret_cast<const char16_t*>(a.p), size_t(a.n)), unsigned(mask), size_t(max > 0 ? max : 0), kana);
    jobjectArray arr = env->NewObjectArray(jsize(words.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < words.size(); i++) {
        jstring s = env->NewString(reinterpret_cast<const jchar*>(words[i].data()), jsize(words[i].size()));
        env->SetObjectArrayElement(arr, jsize(i), s);
        env->DeleteLocalRef(s);
    }
    return arr;
}
