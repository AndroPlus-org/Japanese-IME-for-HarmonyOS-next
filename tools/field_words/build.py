#!/usr/bin/env python3
"""分野別の追加辞書の表 (desktop/data/field_words.tsv) を、Verbivium の共有辞書 (CC0) から作る。使い方は README.md

  python3 -I build.py <作業用のフォルダ> <kkc_lex.bin> [今の表] > <新しい表>

1 行に 1 語、読みの順 (UTF-8 の字の並び): 読み、表記、分野の印 (FIELDS の順のビットを 16 進で)、
品詞 (n 名詞・p 人名・l 地名や組織。大文字 = 同じ読みの語が変換の辞書にもある)
"""
import array
import collections
import difflib
import hashlib
import io
import json
import os
import re
import struct
import sys
import unicodedata
import urllib.error
import urllib.parse
import urllib.request
import zipfile

API = 'https://verbivium.com/api/v1'
HERE = os.path.dirname(os.path.abspath(__file__))

# 分野と、Verbivium のタグ。タグの下に増えたタグ (医学の下の「病名・症状」など) は、自動で同じ分野に入る (place)。並びは印のビットの順なので、入れ替えず、後ろに足す (desktop/core/field_words.h・Android 版の FieldWords.kt と同じ)
FIELDS = [
    ('med', ['医学', '介護・福祉']),
    ('sci', ['生物学', '理系', '数学', '化学']),
    ('arch', ['土木・建築', '不動産', '製造・機械']),
    ('hist', ['歴史']),
    ('it', ['it', 'ビジネス', '会計・税務', '法律']),
    ('anime', ['アニメ', '漫画']),
    ('game', ['ゲーム', 'ff14']),
    ('sport', ['スポーツ']),
    ('dance', ['ダンス']),
    ('vtuber', ['vtuber']),
    ('person', ['人名']),
]
VTUBER = 1 << [f for f, _ in FIELDS].index('vtuber')
# 使わないと決めたタグ: 地名 (ほとんどが今の辞書にある町名) など。下に増えたタグも使わない。
# FIELDS にも UNUSED にも無いタグが増えたら、report.py が Issue で知らせる
UNUSED = ['地名', '顔文字', '音楽', '鉄道']
# 使う品詞。short-reading (れい → 宮本麗 のような、名前の一部だけの読み) は普段の言葉の邪魔になるので使わない
POS = {'noun': 'n', 'proper-noun': 'n', 'person': 'p', 'surname': 'p', 'given-name': 'p', 'place': 'l', 'organization': 'l'}
LICENSES = {'CC0-1.0'}
MAX_ADD, MAX_DROP = 0.25, 0.05   # 1 回の更新で増えてよい・減ってよい割合


def get(url):
    req = urllib.request.Request(url, headers={'User-Agent': 'dictionary-build/1.0'})
    with urllib.request.urlopen(req, timeout=120) as r:
        return r.read()


def place(items):
    """Verbivium のタグの一覧を分野に分ける。({分野: [タグ]}, 分野の決まっていない新しいタグ)

    FIELDS にも UNUSED にも無いタグは、親をたどって、初めに見つかった決まりに合わせる"""
    home = {t: name for name, tags in FIELDS for t in tags} | {t: None for t in UNUSED}
    parent = {x['slug']: (x['parent'] or {}).get('slug') for x in items}
    gone = [t for t, name in home.items() if name and t not in parent]
    if gone:
        raise SystemExit(f'使っているタグが一覧に無い ({"、".join(gone)})。名前が変わったのなら FIELDS を直す')
    fields, new = {name: list(tags) for name, tags in FIELDS}, []
    for x in items:
        at, seen = x['slug'], set()
        while at and at not in home and at not in seen:
            seen.add(at)
            at = parent.get(at)
        if at not in home:
            new.append(x)
        elif home[at] and at != x['slug']:
            fields[home[at]].append(x['slug'])
    return fields, new


def cached(work, name, make):
    """取ったものは作業用のフォルダに残し、次からはそれを使う"""
    path = os.path.join(work, name + '.json')
    if not os.path.exists(path):
        with open(path + '.part', 'w', encoding='utf-8') as f:
            json.dump(make(), f, ensure_ascii=False)
        os.replace(path + '.part', path)
    with open(path, encoding='utf-8') as f:
        return json.load(f)


def fetch_list():
    """Verbivium のタグの一覧"""
    items, at = [], ''
    while True:
        page = json.loads(get(f'{API}/tags?limit=100{at}'))
        items += page['items']
        if not page['next_cursor']:
            return items
        at = '&cursor=' + urllib.parse.quote(page['next_cursor'], safe='')


def fetch(work):
    """分野ごとのタグ {分野: [タグ]} と、タグごとの語 {タグ: [語]}"""
    fields, new = place(cached(work, '_tags', fetch_list))
    with open(os.path.join(work, '_new_tags.json'), 'w', encoding='utf-8') as f:   # report.py が読む
        json.dump([{'slug': x['slug'], 'name': x['name'], 'words': x['word_count']} for x in new], f, ensure_ascii=False)
    return fields, {tag: cached(work, tag.replace('/', '_'), lambda: fetch_tag(tag)) for tags in fields.values() for tag in tags}


def fetch_tag(tag):
    try:
        rel = json.loads(get(f'{API}/tags/{urllib.parse.quote(tag, safe="")}/releases/latest?group=open'))
    except urllib.error.HTTPError as e:
        if e.code == 404:   # まだ語の無いタグ
            print(f'{tag}: 公開された語が無い', file=sys.stderr)
            return []
        raise
    ids = set(rel['license']['license_ids'])
    if rel['license']['share_alike'] or not ids <= LICENSES:
        raise SystemExit(f'{tag}: ライセンスが CC0 だけではない ({", ".join(sorted(ids))})')
    words = []
    for f in rel['files']:
        if f['format'] != 'json':
            continue
        if urllib.parse.urlsplit(f['url']).hostname != 'files.verbivium.com':
            raise SystemExit(f'{tag}: 知らない置き場所 {f["url"]}')
        data = get(f['url'])
        if hashlib.sha256(data).hexdigest() != f['sha256']:
            raise SystemExit(f'{tag}: SHA-256 が合わない')
        with zipfile.ZipFile(io.BytesIO(data)) as z:
            words += json.loads(z.read('words.json'))['words']
    if len(words) != rel['word_count']:
        raise SystemExit(f'{tag}: 語の数が合わない ({len(words)} / {rel["word_count"]})')
    return words


def load_lex(path):
    """変換の辞書 kkc_lex.bin の {読み: {表記}} (形は entry/src/main/cpp/engine.cpp の load_lex)"""
    b = memoryview(open(path, 'rb').read())
    ver = struct.unpack_from('<i', b, 4)[0]
    if b[:4] != b'KKL2' or ver not in (1, 2):
        raise SystemExit('kkc_lex.bin の形が分からない')
    v = struct.unpack_from('<12i', b, 8)
    nconn, conn16, nread, nent = v[8:12]
    nr16, ns16 = struct.unpack_from('<2q', b, 56)
    off = 72

    def skip(size):
        nonlocal off
        off = (off + 7) & ~7
        part = b[off:off + size]
        off += size
        return part

    def arr(code, n):
        a = array.array(code)
        a.frombytes(skip(n * a.itemsize))
        return a

    skip(nconn * nconn * (2 if conn16 else 4))
    r_off, e_first = arr('I', nread + 1), arr('I', nread + 1)
    size = 16 if ver == 1 else 10
    ents = skip(nent * size)
    readings, surfaces = arr('H', nr16), bytes(skip(ns16 * 2))
    out, cur = {}, []
    for i in range(nread):
        p = readings[r_off[i]:r_off[i + 1]].tolist()
        cur = p if ver == 1 or i % 16 == 0 else cur[:p[0]] + p[1:]
        words = set()
        for j in range(e_first[i], e_first[i + 1]):
            if ver == 1:
                at, n = struct.unpack_from('<IH', ents, j * size)
            else:
                a, c = struct.unpack_from('<HH', ents, j * size)
                at, n = a | (c & 0x3FF) << 16, c >> 10
            words.add(surfaces[at * 2:(at + n) * 2].decode('utf-16-le', 'replace'))
        out[array.array('H', cur).tobytes().decode('utf-16-le', 'replace')] = words
    return out


def hira(s):
    return ''.join(chr(ord(c) - 0x60) if 'ァ' <= c <= 'ヶ' else c for c in s)


def sounds(s):
    """かなの読みの比べ方: 書き方の揺れ (ヴァ・バ、ヂ・ジ、ー・あ) をそろえる"""
    s = hira(s)
    for a, b in (('ゔぁ', 'ば'), ('ゔぃ', 'び'), ('ゔぇ', 'べ'), ('ゔぉ', 'ぼ'), ('ゔ', 'ぶ'), ('ぢ', 'じ'), ('づ', 'ず'), ('を', 'お')):
        s = s.replace(a, b)
    return re.sub('[ー・ぁぃぅぇぉあいうえお]', '', s)


ROMA = {}
for row, cons in (('かきくけこ', 'k'), ('がぎぐげご', 'g'), ('さしすせそ', 's'), ('ざじずぜぞ', 'z'), ('たちつてと', 't'), ('だぢづでど', 'd'), ('なにぬねの', 'n'),
                  ('はひふへほ', 'h'), ('ばびぶべぼ', 'b'), ('ぱぴぷぺぽ', 'p'), ('まみむめも', 'm'), ('らりるれろ', 'r'), ('わ', 'w'), ('ん', 'n'), ('ゔ', 'b')):
    for ch in row:
        ROMA[ch] = cons
SAME = str.maketrans({'l': 'r', 'v': 'b', 'c': 'k', 'q': 'k', 'x': 'k', 'j': 'z', 'f': 'h', 'g': 'k', 'd': 't', 'z': 's'})


def spelled_like(reading, word):
    """英字の表記が、その読みで読めそうか (子音の並びの近さ)。英訳 (どくしんりょう → Dormitory) を外す"""
    a = ''.join(ROMA.get(c, '') for c in hira(reading)).translate(SAME)
    w = re.sub('[^a-z]', '', word.lower())
    for x, y in (('sh', 's'), ('ch', 's'), ('th', 's'), ('ph', 'h'), ('ck', 'k'), ('ce', 's'), ('ci', 's'), ('ng', 'n')):
        w = w.replace(x, y)
    b = re.sub(r'(.)\1+', r'\1', re.sub('[aeiouyw]', '', w).translate(SAME))
    return bool(a and b) and difflib.SequenceMatcher(None, re.sub(r'(.)\1+', r'\1', a), b).ratio() >= 0.7


LETTERS = dict(zip('abcdefghijklmnopqrstuvwxyz', 'えー びー しー でぃー いー えふ じー えいち あい じぇー けー える えむ えぬ おー ぴー きゅー あーる えす てぃー ゆー ぶい だぶりゅー えっくす わい ぜっと'.split()))


def spelled_out(reading, word):
    """英字を 1 字ずつ読む略語 (いーびーえす → EBS)"""
    return word.isalpha() and reading == ''.join(LETTERS.get(c, '?') for c in word.lower())


def clean(word):
    """(読み, 表記, 品詞)。使えない語は None"""
    pos = POS.get(word['pos'])
    r = hira(unicodedata.normalize('NFKC', word['reading'])).replace('・', '').replace(' ', '')
    s = unicodedata.normalize('NFKC', word['surface']).strip()
    s = re.sub('(?<=[ぁ-ヶー])[―‐−-](?![A-Za-z0-9])', 'ー', s)   # クラトフスキ― (長音の打ち間違い)
    if not pos or not 2 <= len(r) <= 32 or not 1 <= len(s) <= 32 or len(s) > 2 * len(r) or not re.fullmatch('[ぁ-ゔー]+', r) or r[0] == 'ー':
        return None
    # 読みに無いもの (注・番号・飾り) の付いた表記は使わない。人名・作品名に多い ☆♪ なども、読みから打てる形だけにする
    if not re.fullmatch(r"[぀-ヿ一-鿿㐀-䶿豈-﫿𠀀-𯿿々〆〇ヶA-Za-zÀ-ÿ0-9 .&'+#/-]+", s) or s[0] in " .&'+#/-・":
        return None
    if hira(s) == r:   # かなだけの語は変換の辞書に無くても出るので、長いカタカナだけ (途中で切れないように)
        return (r, s, pos) if len(r) >= 5 and re.fullmatch('[ァ-ヺー]+', s) else None
    kana, kanji, latin = re.search('[ぁ-ヺ]', s), re.search('[㐀-鿿豈-﫿𠀀-𯿿々〇]', s), re.search('[A-Za-zÀ-ÿ0-9]', s)
    if len(re.findall('[㐀-鿿豈-﫿𠀀-𯿿]', s)) > len(r):   # かぶ → 株式会社 (略した読み)
        return None
    if not kana and not kanji:
        return (r, s, pos) if re.search('[A-Za-z]', s) and (spelled_out(r, s) or spelled_like(r, s)) else None
    if not kanji:   # かなだけか、かなと英数字: かなの所が読みに順に出てくること。英数字の無い表記は、読みと同じ音であること
        if not latin:
            return (r, s, pos) if sounds(s) == sounds(r) else None
        if sounds(re.sub('[^ぁ-ヺー]', '', s)) == sounds(r):   # ぽいずん → ポイズンII (英数字を読んでいない)
            return None
    at, want = 0, sounds(r)
    for part in re.findall('[ぁ-ヺー]+', s.replace('ヶ', '').replace('ヵ', '')):
        x = sounds(part).replace('は', '').replace('へ', '').replace('の', '').replace('つ', '').replace('っ', '')
        y = want.replace('は', '').replace('へ', '').replace('の', '').replace('つ', '').replace('っ', '')
        i = y.find(x, at)
        if i < 0:
            return None
        at = i + len(x)
    return r, s, pos


def bare(s):
    return re.sub('[ ・]', '', s)


def read_list(name):
    with open(os.path.join(HERE, name), encoding='utf-8') as f:
        return [line.rstrip('\n').split('\t') for line in f if line.strip() and not line.startswith('#')]


def build(fields, tags, lex):
    block = {(r, s) for r, s, *_ in read_list('block.tsv')}
    vtubers = [w for t in fields['vtuber'] for w in tags[t]]
    vt_names = {bare(unicodedata.normalize('NFKC', w['surface'])) for w in vtubers} | {bare(x[0]) for x in read_list('vtuber.tsv')}
    # アニメなどの分野にある VTuber の名前・苗字・下の名前は、VTuber の分野だけに入れる (オフのときに出ないように)
    heads, tails = collections.Counter(), collections.Counter()
    for w in vtubers:
        s = bare(w['surface'])
        for i in range(1, len(s)):
            heads[s[:i]] += 1
            tails[s[i:]] += 1
    stats = collections.defaultdict(collections.Counter)
    out = {}
    for bit, (name, names) in enumerate(fields.items()):
        seen = set()
        for word in (w for t in names for w in tags[t]):
            key = (word['reading'], word['surface'])
            if key in seen:
                continue
            seen.add(key)
            c = stats[name]
            c['元'] += 1
            w = clean(word)
            if not w or w[:2] in block:
                c['使えない'] += 1
                continue
            r, s, pos = w
            if s in lex.get(r, ()):
                c['辞書にある'] += 1
                continue
            if hira(s) == r and r in lex or not re.search('[ぁ-鿿㐀-䶿豈-﫿𠀀-𯿿]', s) and r in lex:   # 英字とカタカナの表記は、ほかの書き方の無い読みだけ (もじゅーる → MODULE は要らない)
                c['使えない'] += 1
                continue
            mark = 1 << bit
            if mark != VTUBER and (bare(s) in vt_names or word['pos'] in ('surname', 'given-name') and (heads[s] or tails[s])):
                c['VTuber へ'] += 1
                mark = VTUBER
            else:
                c['入れた'] += 1
            old = out.get((r, s))
            out[r, s] = (old[0] | mark, old[1]) if old else (mark, pos.upper() if r in lex else pos)
    return out, stats


def main():
    work, lex_path = sys.argv[1:3]
    os.makedirs(work, exist_ok=True)
    fields, tags = fetch(work)
    table, stats = build(fields, tags, load_lex(lex_path))
    rows = [f'{r}\t{s}\t{m:x}\t{p}' for (r, s), (m, p) in table.items()]
    rows.sort(key=lambda x: x.encode('utf-8'))
    note = [f'{len(rows)} 語']
    if len(sys.argv) > 3:
        old = set(open(sys.argv[3], encoding='utf-8').read().splitlines())
        words = lambda x: {tuple(line.split('\t')[:2]) for line in x}
        add, drop = len(words(rows) - words(old)), len(words(old) - words(rows))
        note = [f'追加 {add}、削除 {drop}、合計 {len(rows)} 語']
        if old and (add > len(old) * MAX_ADD or drop > len(old) * MAX_DROP):
            raise SystemExit(f'{note[0]}: 変わった行が多すぎる')
    own = dict(FIELDS)
    for name, names in fields.items():
        if more := [t for t in names if t not in own[name]]:
            note.append(f'{name} に自動で入れたタグ: {"、".join(more)}')
    for name, c in stats.items():
        note.append(f'{name}: ' + '、'.join(f'{k} {n}' for k, n in c.items()))
    print('\n'.join(note), file=sys.stderr)
    sys.stdout.reconfigure(encoding='utf-8', newline='\n')
    print('\n'.join(rows))


if __name__ == '__main__':
    main()
