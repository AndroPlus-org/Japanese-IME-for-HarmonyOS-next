// 近くの駅・市区町村の候補 (よこは → 横浜駅・横浜市) の試験。core_test.cpp の main の中に入れる (conv・keys・expect・failures・work を使う)
{
    std::error_code ec;
    fs::remove(work / "learned_near.json", ec);
    fs::remove(work / "userdict_near.json", ec);
    Learning nl(work / "learned_near.json");
    UserDict nd(work / "userdict_near.json");
    std::string table;
    {
        std::ifstream f(fs::path(__FILE__).parent_path() / ".." / "data" / "near_places.tsv", std::ios::binary);
        table.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
    }
    auto ok = [&](const std::string& name, bool good) {
        printf("%s near: %s\n", good ? "ok  " : "FAIL", name.c_str());
        if (!good) failures++;
    };
    auto has = [](const std::vector<u16>& v, const u16& x) { return std::find(v.begin(), v.end(), x) != v.end(); };
    auto at = [](const std::vector<u16>& v, const u16& x) { return int(std::find(v.begin(), v.end(), x) - v.begin()); };
    NearPlaces places;
    places.attach(table.data(), table.size());
    ok("nothing before the place is known", !places.ready() && places.find(u"よこは").empty());

    double lat = 0, lng = 0;
    ok("locate city", places.locate("横浜市", lat, lng) && std::abs(lat - 35.45) < 0.05 && std::abs(lng - 139.63) < 0.05);
    ok("locate station", places.locate("横浜駅", lat, lng) && std::abs(lat - 35.466) < 0.01);
    ok("locate without the word station", places.locate("横浜", lat, lng) && std::abs(lat - 35.466) < 0.01);
    ok("locate unknown name", !places.locate("無い名前", lat, lng) && !places.locate("", lat, lng));

    places.set_here(35.466, 139.623);
    ok("nearest station", !places.stations(3).empty() && places.stations(3)[0] == u"横浜駅");
    {
        const auto v = places.find(u"よこは");
        ok("by distance", v.size() >= 2 && v[0] == u"横浜駅" && v[1] == u"横浜市");
        ok("one kana is too short", places.find(u"よ").empty());
        ok("only a few", places.find(u"しん").size() <= 2 && places.find(u"しんよ").size() <= 3);
        const auto w = places.find(u"しながわ");
        ok("whole name of a station: without 駅 too", w.size() >= 2 && w[0] == u"品川" && w[1] == u"品川駅");
        ok("far places are not offered", !has(places.find(u"さっぽろ"), u"札幌駅"));
        ok("next kana", has(places.find(u"よこ", {u"は"}), u"横浜駅") && places.find(u"よこ", {u"ぬ"}).empty());
    }

    Composer p(&conv, &nl, &nd), q(&conv, &nl, &nd);
    p.set_places(&places);
    auto clear = [&] { keys(p, "{esc}{esc}{esc}"); keys(q, "{esc}{esc}{esc}"); };
    auto cands = [&](Composer& c, const char* k) {
        keys(c, k);
        std::vector<u16> v = c.view().cands;
        return v;
    };
    ok("typing", has(cands(p, "tusi"), u"都筑区") == false); clear();   // 読みが違うものは出ない (つづき)
    ok("typing: city", at(cands(p, "yokoha"), u"横浜駅") < 8); clear();
    {   // いくつかの打ち方で、1 位は変わらず、ほかの候補も無くならない
        bool top = true, kept = true;
        for (const char* k : {"yokoha", "sina", "sinagawa", "kawasaki", "tuzu", "kyou", "minami", "watasiha", "kinou", "sinyoko"}) {
            const auto a = cands(p, k), b = cands(q, k);
            top = top && !a.empty() && !b.empty() && a[0] == b[0];
            for (auto& x : b) if (!has(a, x)) { kept = false; printf("     %s: %s is lost\n", k, u8(x).c_str()); }
            clear();
        }
        ok("first candidate is unchanged", top);
        ok("other candidates are kept", kept);
    }
    {   // 打ちかけの子音に合わないものは出さない
        ok("pending consonant", has(cands(p, "yokoh"), u"横浜駅")); clear();
        ok("pending consonant, no match", !has(cands(p, "yokon"), u"横浜駅")); clear();
    }
    {   // 選んで確定できる。場所を消すと出なくなる
        keys(p, "sinnyokoha");
        const int i = at(p.view().cands, u"新横浜駅");
        ok("shown while typing", i < int(p.view().cands.size()));
        for (int k = 0; k < i; k++) keys(p, "{tab}");
        keys(p, "{enter}");
        expect("near: pick", p.take_commit(), u"新横浜駅");
        clear();
        p.clear_recent();
    }
    p.options.secure_field = true;   // 岸根公園駅 は変換の候補には出ない
    ok("not in a password field", !has(cands(p, "kisine"), u"岸根公園駅")); clear();
    p.options.secure_field = false;
    ok("offered again", has(cands(p, "kisine"), u"岸根公園駅")); clear();
    ok("place is the only source", has(cands(p, "kisine"), u"岸根公園駅") && !has(cands(q, "kisine"), u"岸根公園駅")); clear();
    places.clear();
    ok("off", places.find(u"よこは").empty() && places.stations(3).empty());
}
