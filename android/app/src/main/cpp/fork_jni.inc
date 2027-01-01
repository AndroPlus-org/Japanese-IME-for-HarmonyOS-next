// このフォークだけの予測と候補のための JNI (jni.cpp の終わりで読み込む)

namespace {
struct JStr {   // Java の文字列を、使う間だけ UTF-16 で見る
    JNIEnv* env;
    jstring s;
    const jchar* p;
    int n;
    JStr(JNIEnv* e, jstring x) : env(e), s(x), p(e->GetStringChars(x, nullptr)), n(int(e->GetStringLength(x))) {}
    ~JStr() { env->ReleaseStringChars(s, p); }
    JStr(const JStr&) = delete;
    const uint16_t* u() const { return reinterpret_cast<const uint16_t*>(p); }
};
}  // namespace

// 予測: 読みが prefix で始まり、その次の字が next のどれかの語 (next が空なら絞らない)。作品名ばかりの語は出さない
extern "C" JNIEXPORT jobjectArray JNICALL Java_com_shunti_japaneseime_Engine_nativeCompleteNext(JNIEnv* env, jclass, jlong p, jstring prefix, jstring next,
                                                                                              jint maxExtra, jint maxOut) {
    auto* h = reinterpret_cast<Handle*>(p);
    std::vector<std::u16string> words;
    if (h && maxOut > 0) {
        const JStr a(env, prefix), b(env, next);
        std::vector<uint16_t> out(1 << 12);
        std::vector<int32_t> costs(static_cast<size_t>(maxOut));
        const int n = kkc_complete_next(h->e, 0, a.u(), a.n, b.u(), b.n, maxExtra, maxOut, out.data(), int(out.size()), costs.data());
        for (int i = 0, st = 0; i < n; i++) {
            int e = st;
            while (out[size_t(e)]) e++;
            if (costs[size_t(i)] < KKC_TITLE_COST) words.emplace_back(reinterpret_cast<const char16_t*>(out.data()) + st, size_t(e - st));
            st = e + 1;
        }
    }
    jobjectArray arr = env->NewObjectArray(jsize(words.size()), env->FindClass("java/lang/String"), nullptr);
    for (size_t i = 0; i < words.size(); i++) {
        jstring s = env->NewString(reinterpret_cast<const jchar*>(words[i].data()), jsize(words[i].size()));
        env->SetObjectArrayElement(arr, jsize(i), s);
        env->DeleteLocalRef(s);
    }
    return arr;
}

// prefix で始まる同じ読みで、表記 a と b の両方を書けるか (同じ語の書き方違いの見分け)
extern "C" JNIEXPORT jboolean JNICALL Java_com_shunti_japaneseime_Engine_nativeSameReading(JNIEnv* env, jclass, jlong p, jstring prefix, jstring a, jstring b) {
    auto* h = reinterpret_cast<Handle*>(p);
    if (!h) return JNI_FALSE;
    const JStr x(env, prefix), y(env, a), z(env, b);
    return kkc_same_reading(h->e, x.u(), x.n, y.u(), y.n, z.u(), z.n) ? JNI_TRUE : JNI_FALSE;
}

// 表記の読み (いちばんありそうなもの)。分からなければ空
extern "C" JNIEXPORT jstring JNICALL Java_com_shunti_japaneseime_Engine_nativeReadingOf(JNIEnv* env, jclass, jlong p, jstring text) {
    auto* h = reinterpret_cast<Handle*>(p);
    std::vector<uint16_t> out;
    int n = 0;
    if (h) {
        const JStr t(env, text);
        out.resize(size_t(t.n) * 80 + 640);
        n = kkc_reading_of(h->e, t.u(), t.n, out.data(), int(out.size()));
        int k = 0;
        while (k < n && out[size_t(k)] != u'\n') k++;
        n = k;
    }
    return env->NewString(reinterpret_cast<const jchar*>(out.data()), jsize(n > 0 ? n : 0));
}

// 表記 1 語の読みを、prefix で始まる読みの中から (速い)。無ければ空
extern "C" JNIEXPORT jstring JNICALL Java_com_shunti_japaneseime_Engine_nativeWordReading(JNIEnv* env, jclass, jlong p, jstring prefix, jstring word) {
    auto* h = reinterpret_cast<Handle*>(p);
    uint16_t out[64];
    int n = 0;
    if (h) {
        const JStr a(env, prefix), w(env, word);
        n = kkc_word_reading(h->e, a.u(), a.n, w.u(), w.n, out, 64);
    }
    return env->NewString(reinterpret_cast<const jchar*>(out), jsize(n));
}

// 直前の変換の 1 位で、打ち間違いを直した所 (読みの [始まり, 終わり) の並び)。nativeConvert と同じスレッドで、その直後に呼ぶ
extern "C" JNIEXPORT jintArray JNICALL Java_com_shunti_japaneseime_Engine_nativeTypoSpans(JNIEnv* env, jclass, jlong p) {
    auto* h = reinterpret_cast<Handle*>(p);
    int32_t out[64];
    const int n = h ? 2 * std::max(0, kkc_typo_spans(h->e, out, 64)) : 0;
    jintArray a = env->NewIntArray(jsize(n));
    if (n > 0) env->SetIntArrayRegion(a, 0, jsize(n), reinterpret_cast<const jint*>(out));
    return a;
}

// 打ち間違いの直しを、今だけ切る・戻す (打ったままの形の候補を作るため)。nativeConvert と同じスレッドで
extern "C" JNIEXPORT void JNICALL Java_com_shunti_japaneseime_Engine_nativeSetTypo(JNIEnv*, jclass, jlong p, jboolean on) {
    auto* h = reinterpret_cast<Handle*>(p);
    if (h) kkc_set_typo(h->e, on ? 1 : 0, 0);
}
