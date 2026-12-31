// 辞書の同期 (フォークだけの機能)。Windows 版と同じ core/dict_sync.h を、端末の中のファイルに対して動かすだけ。
// 同期ファイル (Google ドライブなど) の読み書きは Kotlin 側 (DictSync.kt) が Android のファイルの仕組みで行う。ここは通信しない
#include <jni.h>

#include <string>

#include "../../../../../desktop/core/dict_sync.h"

// ビルドのファイルの一覧を増やさないように、使う分だけここで取り込む
#include "../../../../../desktop/core/store.cpp"
#include "../../../../../desktop/core/text.cpp"

namespace {
std::string utf8(JNIEnv* env, jstring s) {
    const char* c = env->GetStringUTFChars(s, nullptr);
    std::string o(c ? c : "");
    if (c) env->ReleaseStringUTFChars(s, c);
    return o;
}
}  // namespace

// dir = アプリのファイルの置き場 (userdict.json のある所)、file = 同期ファイルの写し。
// deletes: 0 大量の削除は待つ, 1 伝える, 2 消さずに戻す。返り値 = [結果の番号, 足した, 直した, 消した, 送った, 待っている削除]
extern "C" JNIEXPORT jintArray JNICALL Java_com_shunti_japaneseime_DictSync_nativeSync(JNIEnv* env, jclass, jstring dir, jstring file, jboolean auto_words,
                                                                                    jboolean repair, jint deletes) {
    using namespace shunti::dict_sync;
    Result r;
    try {
        const fs::path d = utf8(env, dir);
        Options o = options_for(d, Config());
        o.file = utf8(env, file);
        o.auto_words = auto_words;
        o.repair = repair;
        o.deletes = deletes == 1 ? Options::Deletes::Send : deletes == 2 ? Options::Deletes::Restore : Options::Deletes::Hold;
        r = sync(o);
    } catch (...) {
        r = Result();
        r.code = Code::Busy;   // 空きの不足など。元のファイルは書き終えてから置き換えるので、途中の物は残らない
    }
    const jint v[6] = {jint(r.code), r.added, r.changed, r.removed, r.sent, r.held};
    jintArray a = env->NewIntArray(6);
    if (a) env->SetIntArrayRegion(a, 0, 6, v);
    return a;
}
