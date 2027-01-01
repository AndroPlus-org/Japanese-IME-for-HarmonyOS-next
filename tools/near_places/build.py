"""近くの地名・駅名の候補に使う表 (desktop/data/near_places.tsv) を、Wikidata (CC0) から作る。

  python3 -I build.py <作業用のフォルダ> > ../../desktop/data/near_places.tsv

1 行に 1 か所: 読み、表記、緯度、経度 (1/1000 度)。読みの順に並べる。
Wikidata にかなの無い駅は、英語の名前 (Oita Station) をかなに直して補う。それで正しく読めないものは kana.tsv に手で書いてある。
問い合わせの結果はフォルダに残し、次からはそれを使う。

  python3 -I build.py <作業用のフォルダ> <今の表> > <新しい表>

今の表を渡すと、そこからの変更だけを入れる (毎月の自動の更新 .github/workflows/near-places.yml で使う)。決まりは update を参照。
"""
import csv
import io
import os
import re
import sys
import time
import unicodedata
import urllib.parse
import urllib.request

UA = 'shunti-ime-dict/1.0 (https://github.com/shuntilettuce/Japanese-IME-for-HarmonyOS-next)'
# 今ある駅だけ (廃止日のあるもの、使われていない・計画中のものは外す)
STATION = '''SELECT DISTINCT ?i ?l ?k ?en ?c ?d WHERE {
  ?i wdt:P31/wdt:P279* wd:Q55488; schema:dateModified ?d; wdt:P17 wd:Q17; wdt:P625 ?c; rdfs:label ?l. FILTER(LANG(?l)="ja")
  FILTER NOT EXISTS { ?i wdt:P576|wdt:P3999|wdt:P730 ?e }
  OPTIONAL { ?i wdt:P5817 ?st } FILTER(!BOUND(?st) || ?st IN (wd:Q55654238))
  OPTIONAL { ?i wdt:P1814 ?k } OPTIONAL { ?i rdfs:label ?en. FILTER(LANG(?en)="en") }
}'''
# 今の市区町村 (全国地方公共団体コードがあり、廃止日の無いもの)
CITY = '''SELECT DISTINCT ?i ?l ?k ?en ?c ?d WHERE {
  { ?i wdt:P31/wdt:P279* wd:Q1054813 } UNION { ?i wdt:P31 wd:Q137773 } UNION { ?i wdt:P31 wd:Q5327704 }
  ?i wdt:P429 ?code; schema:dateModified ?d; wdt:P625 ?c; rdfs:label ?l. FILTER(LANG(?l)="ja")
  FILTER NOT EXISTS { ?i wdt:P576 ?e }
  OPTIONAL { ?i wdt:P1814 ?k } OPTIONAL { ?i rdfs:label ?en. FILTER(LANG(?en)="en") }
}'''
# 貨物だけの駅。人も乗れるのに貨物駅とだけ分かるものは PASSENGER に書いて残す
FREIGHT = 'SELECT DISTINCT ?i WHERE { ?i wdt:P31 wd:Q55493; wdt:P17 wd:Q17 }'
PASSENGER = {'水沢駅', '北野桝塚駅', '名電築港駅'}
KANA = re.compile('[ぁ-ゖー]+')
# 今の表に変更だけを入れるときの決まり (update)
WAIT_DAYS = 7               # Wikidata でこの日数のうちに書き換えられた所は、次の回まで待つ (いたずらや間違いが直されるのを待つ)
NEAR = 15                   # 同じ所とみなすずれ (1/1000 度。約 1.5 km)
NEAR_CITY = 400             # 市区町村は、役所と真ん中の 2 つの位置を持つものがあるので広めに見て (約 40 km)、今の表の位置のままにする
STILL = 3                   # これ以下のずれなら、今の表の位置のままにする (約 300 m)
MAX_ADD, MAX_DROP = 150, 60   # 1 回でこれより多く変わるのはおかしいので、表を作らずに止まる
NEEDED = {'横浜駅', '横浜市', '新横浜駅', '岸根公園駅', '品川駅', '札幌駅'}   # 試験で使う所
SYL = {}
for row in ('a i u e o', 'ka ki ku ke ko', 'sa shi su se so', 'ta chi tsu te to', 'na ni nu ne no', 'ha hi fu he ho', 'ma mi mu me mo', 'ya - yu - yo',
            'ra ri ru re ro', 'wa - - - -', 'ga gi gu ge go', 'za ji zu ze zo', 'da - - de do', 'ba bi bu be bo', 'pa pi pu pe po'):
    for r, k in zip(row.split(), {'a': 'あいうえお', 'k': 'かきくけこ', 's': 'さしすせそ', 't': 'たちつてと', 'n': 'なにぬねの', 'h': 'はひふへほ', 'm': 'まみむめも', 'y': 'や-ゆ-よ',
                                  'r': 'らりるれろ', 'w': 'わ----', 'g': 'がぎぐげご', 'z': 'ざじずぜぞ', 'd': 'だ--でど', 'b': 'ばびぶべぼ', 'p': 'ぱぴぷぺぽ'}[row[0]]):
        if r != '-':
            SYL[r] = k
for r, k in {'ky': 'き', 'gy': 'ぎ', 'sh': 'し', 'j': 'じ', 'ch': 'ち', 'ny': 'に', 'hy': 'ひ', 'by': 'び', 'py': 'ぴ', 'my': 'み', 'ry': 'り'}.items():
    for v, y in zip('auo', 'ゃゅょ'):
        SYL[r + v] = k + y
# 駅ではないもの、会社名の付いた項目 (同じ駅が、ふつうの名前でもある)
SKIP = re.compile('信号|貨物|操車|^(JR(東日本|西日本|東海|九州|四国|北海道)|東京メトロ|大阪メトロ|西武練馬|都営練馬|阪急電鉄|近畿日本鉄道|埼玉新都市交通|小田急電鉄|京浜急行電鉄|京成電鉄|東急電鉄|京王電鉄|東武鉄道|西武鉄道|相模鉄道|相鉄|名古屋鉄道|名古屋臨海高速鉄道|京阪電気鉄道|南海電気鉄道|神戸新交通|広島高速交通|新幹線|つくばエクスプレス|.*(市営地下鉄|市地下鉄|都営地下鉄|市交通局|モノレール|ライナー)).*駅$')


def fetch(query, path):
    if not os.path.exists(path):
        req = urllib.request.Request('https://query.wikidata.org/sparql?' + urllib.parse.urlencode({'query': query}), headers={'Accept': 'text/csv', 'User-Agent': UA})
        for left in (2, 1, 0):   # 混んでいて断られたら、少し待ってやり直す
            try:
                with urllib.request.urlopen(req, timeout=300) as r:
                    data = r.read()
                break
            except OSError:
                if not left:
                    raise
                time.sleep(60)
        with open(path, 'wb') as f:
            f.write(data)
    with io.open(path, encoding='utf-8', newline='') as f:
        return list(csv.DictReader(f))


def from_english(en, surface):
    """英語の駅名をかなに。読めない綴りや、長音がどちらか決まらないものは空"""
    m = re.fullmatch(r"(.+?) (?:[Ss]tation|[Tt]ram [Ss]top|stop)(?: \(.*\))?", en)
    if not m:
        return ''
    s = unicodedata.normalize('NFC', m[1]).lower().replace('ō', 'o^').replace('ū', 'u^').replace('ô', 'o^').replace('û', 'u^')
    s = re.sub(r"[\s\-‐'’.]+", '|', s)   # shin'ei・Nishi-Ōji
    out, i = '', 0
    while i < len(s):
        if s[i] == '|':
            i += 1
            continue
        if s[i] == '^':
            out += 'う' if s[i - 1] == 'u' else '^'
            i += 1
            continue
        if s[i] in 'nm' and (i + 1 == len(s) or s[i + 1] not in 'aiueoy') and (s[i] == 'n' or s[i + 1:i + 2] in ('m', 'b', 'p')):
            out += 'ん'
            i += 1
            continue
        if s[i:i + 2] in ('kk', 'ss', 'tt', 'pp', 'cc') or s[i:i + 3] == 'tch':
            out += 'っ'
            i += 1
            continue
        for n in (3, 2, 1):
            if s[i:i + n] in SYL:
                out += SYL[s[i:i + n]]
                i += n
                break
        else:
            return ''
    if surface.endswith('町') and out.endswith('ちょ'):   # 長音の印の無い Temmacho
        out += '^'
    out = re.sub('(?<=[とど])\\^(?=り)', 'お', out) if '通' in surface else out
    if out.startswith('と^') and surface[0] == '遠':
        out = 'とお' + out[2:]
    if 'お^' in out and '大' in surface:
        if re.search('[王横桜奥応央欧近逢黄]', surface):   # お^ が 大 か決められない
            return ''
        out = out.replace('お^', 'おお')
    return out.replace('^', 'う')


def hira(s):
    return ''.join(chr(ord(c) - 0x60) if 'ァ' <= c <= 'ヶ' else c for c in s)


def near(a, b, far=NEAR):
    return abs(a[2] - b[2]) <= far and abs(a[3] - b[3]) <= far


def update(old, new, fresh):
    """今の表 old に、作り直した表 new との違いを入れる。fresh = 最近書き換えられた所 (足さず、名前が変わったらしい今の行も消さない)"""
    left, out, moved, added, waiting = {}, [], 0, [], []
    for q in old:
        left.setdefault(q[:2], []).append(q)
    for p in new:
        far = NEAR if p[1].endswith('駅') else NEAR_CITY
        same = [q for q in left.get(p[:2], []) if near(p, q, far)]
        if same:
            q = min(same, key=lambda q: abs(p[2] - q[2]) + abs(p[3] - q[3]))
            left[p[:2]].remove(q)
            keep = p in fresh or far == NEAR_CITY or near(p, q, STILL)
            moved += not keep
            out.append(q if keep else p)
        else:
            (waiting if p in fresh else added).append(p)
    gone = [q for v in left.values() for q in v]
    kept = [q for q in gone if any(near(p, q) for p in waiting)]
    dropped = len(gone) - len(kept)
    print(f'追加 {len(added)}、削除 {dropped}、位置の変更 {moved}、次の回まで待つ {len(waiting)}', file=sys.stderr)
    if len(added) > MAX_ADD or dropped > MAX_DROP:
        sys.exit('変わった所が多すぎるので、表を書き換えない')
    bad = [p for p in added if not (KANA.fullmatch(p[0]) and len(p[1]) <= 25 and 20000 < p[2] < 46000 and 122000 < p[3] < 154000)]
    if bad:
        sys.exit(f'おかしな行がある: {bad}')
    out = sorted(out + added + kept)
    if NEEDED - {p[1] for p in out}:
        sys.exit(f'試験で使う所が無い: {NEEDED - {p[1] for p in out}}')
    return out


def main():
    work = sys.argv[1]
    os.makedirs(work, exist_ok=True)
    with open(os.path.join(os.path.dirname(os.path.abspath(__file__)), 'kana.tsv'), encoding='utf-8') as f:
        lines = [line.rstrip('\n').split('\t') for line in f]
    hand = {x[0]: x[1] for x in lines if len(x) == 2}            # Wikidata にかなが無いもの
    wrong = {x[0]: (x[2], x[1]) for x in lines if len(x) == 3}   # Wikidata のかなが違うもの (3 列目がその読み)
    freight = {r['i'] for r in fetch(FREIGHT, os.path.join(work, 'freight.csv'))}
    places, lost, filled, settled = set(), set(), {}, set()
    since = time.strftime('%Y-%m-%d', time.gmtime(time.time() - WAIT_DAYS * 86400))
    for name, query in (('station', STATION), ('city', CITY)):
        by = {}
        for r in fetch(query, os.path.join(work, name + '.csv')):
            by.setdefault(r['i'], []).append(r)
        for rows in by.values():
            r = min(rows, key=lambda r: (r['c'], r['l'], r['en']))   # 位置が 2 つあっても、いつも同じほうを使う
            surface = re.sub(r'\s*[(（].*', '', r['l']).strip()
            m = re.fullmatch(r'Point\((-?[\d.]+) (-?[\d.]+)\)', r['c'])
            if not m or len(surface) < 2 or (name == 'station' and (not surface.endswith('駅') or SKIP.search(surface))):
                continue
            if r['i'] in freight and surface not in PASSENGER:
                continue
            tail = 'えき' if name == 'station' and surface.endswith('駅') else ''
            kanas = {re.sub(r'\s', '', x['k']) for x in rows if x['k']}
            kanas = {k for k in kanas if KANA.fullmatch(k)}
            if tail:
                kanas = {k if k.endswith(tail) else k + tail for k in kanas}
            base = surface[:-1] if tail else surface
            if base in wrong:
                kanas = {wrong[base][1] + tail if k == wrong[base][0] + tail else k for k in kanas}
            if not kanas and base in hand:
                kanas = {hand[base] + tail}
            if not kanas and tail:
                k = hira(base) if KANA.fullmatch(hira(base)) else from_english(r['en'], base)
                if k:
                    kanas = {k + tail}
                    filled[surface] = k
            if not kanas and name == 'city' and KANA.fullmatch(surface[:-1]) and surface[-1] == '市':
                kanas = {surface[:-1] + 'し'}
            if not kanas:
                lost.add(surface + ' ' + r['en'])
                continue
            for k in kanas:
                places.add((k, surface, round(float(m[2]) * 1000), round(float(m[1]) * 1000)))
                if r['d'] < since:
                    settled.add((k, surface, round(float(m[2]) * 1000), round(float(m[1]) * 1000)))
    # 同じ名前の駅が隣り合うもの (会社ごとに分かれている) は 1 つに
    out = []
    for p in sorted(places):
        if not any(q[:2] == p[:2] and near(q, p) for q in out[-30:]):
            out.append(p)
    if len(sys.argv) > 2:
        with open(sys.argv[2], encoding='utf-8') as f:
            old = [(k, s, int(a), int(b)) for k, s, a, b in (line.rstrip('\n').split('\t') for line in f)]
        out = update(old, out, places - settled)
    sys.stdout.reconfigure(encoding='utf-8', newline='\n')
    for p in out:
        print(*p, sep='\t')
    print(len(out), '行。英語の名前から読みを補った駅', len(filled), '、読みが分からず外したもの', len(lost), file=sys.stderr)
    with open(os.path.join(work, 'filled.txt'), 'w', encoding='utf-8') as f:
        f.writelines(f'{k}\t{v}\n' for k, v in sorted(filled.items()))
    with open(os.path.join(work, 'lost.txt'), 'w', encoding='utf-8') as f:
        f.writelines(x + '\n' for x in sorted(lost))


if __name__ == '__main__':
    main()
