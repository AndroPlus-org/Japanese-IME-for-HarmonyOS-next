// Composer のうち、フォークだけの機能 (composer.cpp の終わりで読み込む。composer.cpp の中の小さい関数をそのまま使うため)。
// 上流の更新とぶつかりにくいよう、composer.cpp には呼び出しだけを置く

// ---------------------------------------------------------------- 打ったとおりの URL・メールアドレス、式の答え

bool Composer::typed_address() const { return raw_valid_ && !raw_.empty() && is_address(raw_); }

void Composer::add_typed_forms(std::vector<u16>& cands) {
    calc_cands_.clear();
    if (typed_address() && frozen_.empty() && caret_ == kana_.size()) {
        cands.erase(std::remove(cands.begin(), cands.end(), raw_), cands.end());
        cands.insert(cands.begin(), raw_);
        sugg_set_.push_back(raw_);   // 学習はしない
        live_top_ = raw_.substr(0, raw_.size() - std::min(raw_.size(), romaji_.pending().size()));   // 打ちかけの字は、表示のときに後ろへ付く
        typo_top_.clear();
        sugg_typo_.clear();
        return;
    }
    add_english_forms(cands);
    size_t at = 0;
    const u16 a = calc_answer(kana_, at);
    if (a.empty() || cands.empty() || (at == 0 && !frozen_.empty())) return;
    std::vector<u16> add;
    if (at == 0) add.push_back(a);
    add.push_back((live_top_.empty() ? cands[0] : live_top_) + a);   // 1＋1＝2
    size_t to = 1;
    for (auto& x : add) {
        cands.erase(std::remove(cands.begin() + 1, cands.end(), x), cands.end());
        cands.insert(cands.begin() + long(std::min(to++, cands.size())), x);
        sugg_set_.push_back(x);
        calc_cands_.push_back(x);
    }
}

// ---------------------------------------------------------------- 英字の読みで登録した語 (addr → 住所) を文の途中でも

bool Composer::latin_entry(const u16& reading) const {
    if (!dict_) return false;
    for (auto* es : {&dict_->entries(), &dict_->extra_entries()})
        for (auto& e : *es) if (e.reading.size() == reading.size() && to_halfwidth_ascii(e.reading) == reading) return true;
    return false;
}

// addr は打つと あっdr になるので、その形の読みでも網に入れる (addrwo → 住所を)。全部かなになる綴り (sakura) は、ふつうの日本語と
// ぶつかるので入れない。打ち切ったときの候補は typed_words が出す
void Composer::add_latin_forms(std::vector<UserDict::Form>& forms) const {
    static const std::pair<const char16_t*, const char16_t*> PARTICLES[] = {{u"wo", u"を"}, {u"ga", u"が"}, {u"ha", u"は"}, {u"ni", u"に"},
        {u"no", u"の"}, {u"to", u"と"}, {u"de", u"で"}, {u"mo", u"も"}, {u"ya", u"や"}, {u"he", u"へ"}, {u"kara", u"から"}, {u"made", u"まで"},
        {u"desu", u"です"}, {u"da", u"だ"}, {u"na", u"な"}};
    if (!dict_) return;
    auto kana = [&](const u16& s) {
        Romaji rom = romaji_;
        rom.reset();
        u16 k;
        for (char16_t c : s) k += rom.process(c).committed;
        return k + rom.flush();
    };
    auto add = [&](const u16& r, const u16& w) { forms.push_back({r, w, u"ねこ", u"猫", false, 6000}); };   // 打ったままの英字 (addrを) より上に
    for (auto* es : {&dict_->entries(), &dict_->extra_entries()})
        for (auto& e : *es) {
            const u16 r = to_halfwidth_ascii(e.reading);
            if (r.size() < 2 || e.pos == "abbrev" || e.pos == "kaomoji" || !std::all_of(r.begin(), r.end(), is_lower)) continue;
            const u16 k = kana(r);
            if (std::none_of(k.begin(), k.end(), is_lower)) continue;
            add(k, e.word);
            // 後ろの助詞とつながって形が変わるもの (mtgga → mtっが) は、助詞ごと入れる
            for (auto& [p, pk] : PARTICLES)
                if (const u16 x = kana(r + p); x != k + pk) add(x, e.word + pk);
        }
}

// ---------------------------------------------------------------- 予測

// 同じ語の書き方違いか: かな・カタカナ・送り仮名・かなに開くかどうかだけが違い、読みが同じもの。慎重 と 身長 は別の語
bool Composer::same_word(const u16& prefix, const u16& a, const u16& b) const {
    if (to_hiragana(a) == to_hiragana(b)) return true;
    if (!conv_) return false;
    if (conv_->same_variant_group(a, b)) return true;
    auto kanji = [](const u16& s) {
        u16 k;
        for (char16_t c : s) if (!is_kana_cp16(c)) k += c;
        return k;
    };
    const u16 ka = kanji(a), kb = kanji(b);
    const u16 &few = ka.size() <= kb.size() ? ka : kb, &many = ka.size() <= kb.size() ? kb : ka;
    size_t n = 0;
    for (char16_t c : many) if (n < few.size() && c == few[n]) n++;
    if (n < few.size()) return false;
    // かなの語と漢字の語 (さいきん・最近) は、短いうちは両方出す
    if (few.empty()) {
        const u16 r = to_hiragana(ka.empty() ? a : b);
        return r.size() >= 6 && conv_->has_word(r, ka.empty() ? b : a);
    }
    return conv_->same_reading(prefix, a, b);
}

bool Composer::same_pred(const u16& a, const u16& b) const {
    const bool ma = contains(live_mid_, a), mb = contains(live_mid_, b);
    if (ma != mb) return to_hiragana(a) == to_hiragana(b);
    if (ma) return same_word(kana_.substr(live_mid_r_), a.substr(live_mid_s_), b.substr(live_mid_s_));
    return same_word(kana_, a, b);
}

// 打ち間違いを直した形が途中の語 (ありがとうござい) なら、直した読みで続きを引いて「もしかして」に 2 つまで足す
void Composer::add_typo_preds(std::vector<u16>& cands, const std::vector<u16>& next) {
    typo_preds_.clear();
    if (!conv_ || kana_.size() < 4 || (typo_top_.empty() && sugg_typo_.empty())) return;
    if (!live_pred_.empty() || !conv_->complete_next(kana_, next, 1, 6).empty()) return;   // 打ったままの読みで続く語がある (すまーとふ → スマートフォン) なら、直しからの予測は要らない
    const u16 fixed = typo_top_.empty() ? sugg_typo_[0] : typo_top_;
    u16 head, word = fixed, first = kana_.substr(0, 1);   // first = その語の読みの、打った最初の字
    if (!typo_top_.empty() && live_words_.size() > 1) {   // 文の途中: 最後の文節だけ
        const std::vector<Phrase> ph = group_phrases(live_words_);
        if (ph.size() > 1 && fixed.size() > ph.back().surface.size()) {
            head = fixed.substr(0, fixed.size() - ph.back().surface.size());
            word = ph.back().surface;
            first = ph.back().reading.substr(0, 1);
            if (typo_spans_.empty() || size_t(typo_spans_.back().second) + ph.back().reading.size() <= kana_.size()) return;   // 直した所は前の文節
        }
    }
    const bool kana = std::all_of(word.begin(), word.end(), [](char16_t c) { return is_kana_cp16(c); });
    const u16 r = kana ? to_hiragana(word) : conv_->word_reading(first, word);
    if (r.size() < 3) return;
    std::vector<u16> more;
    each_set_phrase([&](const char16_t* reading, const char16_t* text) {
        const u16 x = reading;
        if (r.size() >= 4 && x.size() > r.size() && x.compare(0, r.size(), r) == 0 && continues_with(x, r.size(), next)) push_unique(more, text);
    });
    std::vector<int32_t> costs;
    const std::vector<u16> words = conv_->complete_next(r, next, 6, 6, 0, &costs);
    for (size_t i = 0; i < words.size(); i++) {
        // 直した形で始まる語だけ。読みだけが同じ別の語は、直しの上に当て推量を重ねることになる
        if (costs[i] >= KKC_TITLE_COST || words[i].compare(0, word.size(), word) != 0) continue;
        push_unique(more, words[i]);
    }
    std::vector<u16> kept;
    for (auto& x : more)
        if (kept.size() < 2 && std::none_of(kept.begin(), kept.end(), [&](const u16& y) { return same_word(r, y, x); })) kept.push_back(x);
    more.swap(kept);
    // 消した候補は出さない。続けて打っても・直した読みでも (list_live の gone と同じ)
    auto hidden = [&](const u16& x) {
        if (!learning_) return false;
        for (auto& [q, s] : learning_->hidden_list())
            for (const u16* typed : std::initializer_list<const u16*>{&kana_, &r})
                if (s == x && q.compare(0, std::min(q.size(), typed->size()), *typed, 0, std::min(q.size(), typed->size())) == 0) return true;
        return false;
    };
    size_t at = size_t(std::find(cands.begin(), cands.end(), fixed) - cands.begin());
    at = std::min(at + 1, cands.size());
    for (auto& x : more) {
        const u16 t = head + x;
        if (contains(cands, t) || hidden(t) || hidden(x)) continue;
        cands.insert(cands.begin() + long(at++), t);
        typo_preds_.push_back(t);
        sugg_set_.push_back(t);
        sugg_typo_.push_back(t);
    }
}

// ---------------------------------------------------------------- 打ち間違いを直した文を文節に分ける

// 直しのある文で空白を押したとき。文節が 2 つ以上なら、分けて変換に入る (1 つなら false: 今までどおり文ごとの候補で)
bool Composer::split_corrected() {
    if (!conv_ || live_cands_.empty() || !frozen_.empty()) return false;
    const bool top = !typo_top_.empty() && live_cands_[0] == typo_top_;
    u16 r, s;
    for (auto& w : live_words_) { r += w.reading; s += w.surface; }
    if (r != kana_ || s != live_cands_[0]) return false;
    std::vector<Word> words = split_compounds(live_words_);
    std::vector<Seg> segs;
    size_t wi = 0;
    for (auto& p : group_phrases(words)) {
        Seg g{p.reading, greeting_fix(p.reading, p.surface)};
        g.words = take_words(words, wi, p);
        if (p.head_r < p.reading.size() && p.head_s < p.surface.size()) {
            g.tail_r = p.reading.substr(p.head_r);
            g.tail_s = p.surface.substr(p.head_s);
        }
        segs.push_back(std::move(g));
    }
    if (segs.size() < 2) return false;
    size_t focus = 0;
    if (top) {
        size_t at = 0;
        bool found = false;
        for (size_t i = 0; i < segs.size(); i++) {
            Seg& g = segs[i];
            const int a = int(at), b = int(at += g.reading.size());
            if (std::none_of(typo_spans_.begin(), typo_spans_.end(), [&](const std::pair<int, int>& sp) { return sp.first < b && sp.second > a; })) continue;
            const std::vector<u16> rs = conv_->readings_of(g.surface);
            g.fixed_r = rs.empty() ? g.reading : rs[0];
            g.sugg_set.push_back(g.surface);   // 打った読みと表記が合わないので、学習しない
            g.typo_top = g.surface;
            if (!found && doubtful_first) focus = i;
            found = true;
        }
        if (!found) return false;
    } else {
        // 直しは「もしかして」だけ: 打ったままの文との違いが 1 つの文節に収まるときだけ分け、その文節から直せるようにする
        if (sugg_typo_.empty()) return false;
        const u16 t = sugg_typo_[0];
        size_t a = 0, i = 0;
        while (i < segs.size() && t.compare(a, segs[i].surface.size(), segs[i].surface) == 0 && t.size() > a) a += segs[i++].surface.size();
        size_t z = t.size(), j = segs.size();
        while (j > i + 1 && z >= a + segs[j - 1].surface.size() && t.compare(z - segs[j - 1].surface.size(), segs[j - 1].surface.size(), segs[j - 1].surface) == 0) z -= segs[--j].surface.size();
        if (i >= segs.size() || z <= a) return false;
        // 打ち間違いで細かく切れた所 (より|しく) は、かなだけの隣の文節とまとめて直す (よりしく → よろしく)
        auto plain = [&](size_t k) { return std::all_of(segs[k].surface.begin(), segs[k].surface.end(), is_hira); };
        if (plain(i)) {
            while (j < segs.size() && plain(j)) z += segs[j++].surface.size();
            while (i > 0 && plain(i - 1)) a -= segs[--i].surface.size();
        }
        if (j - i > 3) return false;
        Seg& g = segs[i];
        for (size_t k = i + 1; k < j; k++) {
            g.reading += segs[k].reading;
            g.surface += segs[k].surface;
            g.words.insert(g.words.end(), segs[k].words.begin(), segs[k].words.end());
            g.tail_r.clear();
            g.tail_s.clear();
        }
        segs.erase(segs.begin() + long(i) + 1, segs.begin() + long(j));
        if (segs.size() < 2) return false;
        const u16 fix = t.substr(a, z - a);
        segs[i].others.push_back({fix, segs[i].reading});
        segs[i].sugg_typo.push_back(fix);
        segs[i].sugg_set.push_back(fix);
        focus = i;
    }
    segs_ = std::move(segs);
    tree_.clear();
    whole_.clear();
    first_cands_ = live_cands_;
    first_via_ = "space";
    base_.clear();
    for (auto& g : segs_) base_.push_back({g.reading, g.surface});
    focus_ = focus;
    focus_auto_ = false;
    cand_open_ = false;
    state_ = State::Convert;
    return true;
}

// 直した文節の候補: 2 番目に打ったままの形、その後ろに直した読みのほかの候補 (近づいて・近付いて)
void Composer::add_fixed_cands(Seg& s, size_t i, std::vector<u16>& list) {
    if (s.fixed_r.empty() || !conv_ || list.empty()) return;
    std::vector<u16> put;
    const Conversion plain = conv_->convert_as_typed(left_context(i), s.reading, 3);
    if (!plain.cands.empty()) push_unique(put, plain.cands[0]);
    const size_t typed = put.size();
    for (auto& x : conv_->convert(left_context(i), s.fixed_r, 6).cands) push_unique(put, x);
    for (size_t k = put.size(); k-- > 0;) {
        if (put[k] == list[0]) continue;
        list.erase(std::remove(list.begin() + 1, list.end(), put[k]), list.end());
        list.insert(list.begin() + 1, put[k]);
    }
    push_unique(s.sugg_set, list[0]);
    for (size_t k = typed; k < put.size(); k++) push_unique(s.sugg_set, put[k]);
}

// ---------------------------------------------------------------- 日付

// 12月|25日・令和|8年 のように分かれた日付を 1 つの文節にまとめる (日付全体の候補を出せるように)。後ろの助詞 (25日|に) は付属語のまま
void Composer::merge_dates(std::vector<Seg>& segs) const {
    for (size_t i = 0; i + 1 < segs.size(); i++) {
        if (segs[i].changed) continue;
        u16 reading = segs[i].reading, surface = segs[i].surface;
        for (size_t j = i + 1; j < segs.size() && j <= i + 3; j++) {
            const Seg& t = segs[j];
            if (t.changed) break;
            // 文節の読みのうち、日付になるいちばん長い頭。残りは同じかなで終わる付属語
            size_t k = t.reading.size();
            while (k > 0 && !is_date_reading(reading + t.reading.substr(0, k))) k--;
            const u16 rest = t.reading.substr(k);
            const bool hit = k > 0 && t.surface.size() > rest.size() && t.surface.compare(t.surface.size() - rest.size(), rest.size(), rest) == 0;
            reading += t.reading;
            surface += t.surface;
            if (!hit) continue;
            Seg one{reading, surface};
            one.tail_r = one.tail_s = rest;
            for (size_t q = i; q <= j; q++) one.words.insert(one.words.end(), segs[q].words.begin(), segs[q].words.end());
            segs[i] = std::move(one);
            segs.erase(segs.begin() + long(i + 1), segs.begin() + long(j + 1));
            break;
        }
    }
}

void Composer::note_date_use(const u16& picked) {
    if (flow && !quiet()) flow->record_suggest(u"\x01" + date_shape(picked));
}

// ---------------------------------------------------------------- 活用のつながる候補

// 用言の文節 (着|ている) の候補は、自立語 (き) だけを変換して付属語をつなぐので、ている につながらない名詞 (機・器) が前に並ぶ。
// 文節ごと変換した候補にある表記 (活用のつながるもの) を前に寄せる。語は減らさない
void Composer::prefer_inflected(Seg& s, size_t i, std::vector<u16>& list) {
    if (!conv_ || s.tail_r.empty() || s.words.empty()) return;
    size_t r = 0, k = 0;
    const size_t head = s.reading.size() - s.tail_r.size();
    while (k < s.words.size() && r + s.words[k].reading.size() < head) r += s.words[k++].reading.size();
    if (k >= s.words.size() || !inflects(s.words[k])) return;
    std::vector<u16> front;
    for (auto& c : conv_->convert(left_context(i), s.reading, kCandidates).cands)
        if (c.size() > s.tail_s.size() && c.compare(c.size() - s.tail_s.size(), s.tail_s.size(), s.tail_s) == 0) push_unique(front, c);
    if (front.empty()) return;
    for (auto& x : list) push_unique(front, x);
    list.swap(front);
}

// ---------------------------------------------------------------- 再変換の読み

// 読みの候補 rs を、1 つの語 text としてありそうな順に並べる。地名・人名などの固有名詞 (Mozc の ID 1920〜1929) の読みは、
// ふつうの語の読みがあれば外す (一日 の ひといち)。変換しても text がほとんど出ない読みも外す。top_first = text が 1 位になる読みを先に
std::vector<u16> Composer::word_readings(const u16& text, const std::vector<u16>& rs, const u16& left, bool top_first) const {
    struct R { bool proper, top; double cost; u16 read; };
    std::vector<R> found;
    if (!conv_ || rs.size() < 2) return {};
    for (auto& r : rs) {
        if (!conv_->has_word(r, text)) continue;
        const std::vector<Word> w = conv_->path_pos(r, text);
        const std::vector<u16> cs = conv_->convert(left, r, 10).cands;
        const size_t rank = size_t(std::find(cs.begin(), cs.end(), text) - cs.begin());
        if (rank >= 5) continue;
        found.push_back({!w.empty() && w[0].lid >= 1920 && w[0].lid <= 1929, rank == 0, conv_->plain_cost(left, r, false), r});
    }
    if (std::any_of(found.begin(), found.end(), [](const R& r) { return !r.proper; }))
        found.erase(std::remove_if(found.begin(), found.end(), [](const R& r) { return r.proper; }), found.end());
    std::stable_sort(found.begin(), found.end(), [&](const R& a, const R& b) { return top_first && a.top != b.top ? a.top : a.cost < b.cost; });
    std::vector<u16> out;
    for (auto& f : found) out.push_back(f.read);
    return out;
}

// 表記 text の、reading のほかの読み (一日 → ついたち)。3 つまで
std::vector<u16> Composer::other_readings(const u16& text, const u16& reading, const u16& left) const {
    std::vector<u16> out;
    if (!conv_ || text.empty() || text.size() > 8 || std::none_of(text.begin(), text.end(), [](char16_t c) { return is_kanji_cp16(c); })) return out;
    for (auto& r : word_readings(text, conv_->readings_of(text), left, false)) if (r != reading && out.size() < 3) out.push_back(r);
    return out;
}

// 再変換した文節に、別の読みの候補も足す (右にその読みを添える)。選ぶと、その読みの語として確定する
void Composer::add_other_readings(Seg& s, size_t i, std::vector<u16>& list) {
    if (restore_.empty() || !conv_ || s.surface.size() <= s.tail_s.size()) return;
    const u16 head = s.reading.substr(0, s.reading.size() - s.tail_r.size());
    const u16 text = s.surface.substr(0, s.surface.size() - s.tail_s.size());
    size_t at = std::min<size_t>(list.size(), 4);
    for (auto& r : other_readings(text, head, left_context(i))) {
        int n = 0;
        std::vector<u16> put{r};   // かなの形も (ついたち)
        for (auto& c : conv_->convert(left_context(i), r, 6).cands) push_unique(put, c);
        for (auto& c : put) {
            const u16 x = c + s.tail_s;
            if (n >= 3) break;
            if (contains(list, x)) continue;
            list.insert(list.begin() + long(at++), x);
            s.others.push_back({x, r + s.tail_r});
            n++;
        }
    }
}

// ---------------------------------------------------------------- 日本語モードのまま打つ英単語

static bool is_latin(char16_t c) { return is_upper(c) || is_lower(c); }

bool Composer::after_latin() const {
    if (!english_space) return false;
    u16 left = context_ ? context_() : u16();
    if (left.empty()) left = history_;
    return !left.empty() && (is_latin(left.back()) || is_digit(left.back()));
}

// 英単語を空白で変換して、確定しないで続きを打った (Good 空白 Morning)。続きが大文字ならもう英単語だと分かるので、すぐ空白を入れる。
// 小文字ならまだ分からない (Apple 空白 wokau は Appleを買う) ので、確定した形が英字で始まるときに入れる
void Composer::note_word_gap(const u16& before, char16_t next) {
    if (!english_space || options.space_literal || !space_conv_ || before.empty() || !is_latin(before.back())) return;
    after_word_ = true;
    if (is_upper(next)) put_word_gap();
    else word_gap_ = is_lower(next);
}

void Composer::put_word_gap() {
    commit_ += u' ';
    history_ = tail(history_ + u" ", options.ctx_max);
    ctx_ = tail(ctx_ + u" ", options.ctx_max);
    word_gap_ = false;
}

// 読みの全部が、打ったとおりの英単語か。sure = かなにならない英字が途中に残った綴りだけ (takes は たけす の打ちかけかもしれない)
bool Composer::typed_english(bool sure) const {
    if (!english_ || !english_->ready() || !raw_valid_ || !frozen_.empty() || caret_ != kana_.size() || romaji_.extended() || raw_.size() < 3) return false;
    if (!std::all_of(raw_.begin(), raw_.end(), is_latin)) return false;
    const u16 low = lower(raw_);
    return (sure ? !romaji_only(low) : !reads_as_kana(low)) && english_->has(low);
}

// かなや漢字に英字の小文字が混ざった形 (うp立て) か
bool Composer::half_kana(const u16& t) {
    return std::any_of(t.begin(), t.end(), is_lower) && std::any_of(t.begin(), t.end(), [](char16_t c) { return c >= 0x3000; });
}

void Composer::add_english_forms(std::vector<u16>& cands) {
    if (cands.empty()) return;
    if (half_kana(cands[0]) && typed_english(true)) {   // 打ったとおりの英単語を 1 位に (update → うp立て だった)
        cands.erase(std::remove(cands.begin(), cands.end(), raw_), cands.end());
        cands.insert(cands.begin(), raw_);
        live_top_ = raw_.substr(0, raw_.size() - std::min(raw_.size(), romaji_.pending().size()));
        typo_top_.clear();
    } else if (after_word_ && raw_valid_ && frozen_.empty() && raw_.size() > 1 && std::all_of(raw_.begin(), raw_.end(), is_latin) &&
               english_ && english_->ready() && english_->has(lower(raw_)) && cands[0] != raw_) {   // 英単語の続き (good 空白 time) は 2 番目に
        cands.erase(std::remove(cands.begin(), cands.end(), raw_), cands.end());
        cands.insert(cands.begin() + 1, raw_);
    }
    // カタカナの語の英語 (update) には、先頭だけ大文字の形 (Update) も
    for (size_t i = 0; i < live_sugg_.size(); i++) {
        const u16 w = live_sugg_[i];
        const auto at = std::find(cands.begin(), cands.end(), w);
        if (live_sugg_kinds_[i] != 4 || at == cands.end() || !std::all_of(w.begin(), w.end(), [](char16_t c) { return is_lower(c) || c == u' '; })) continue;
        const u16 x = capital(w);
        if (contains(cands, x)) continue;
        cands.insert(at + 1, x);
        sugg_set_.push_back(x);
    }
}
