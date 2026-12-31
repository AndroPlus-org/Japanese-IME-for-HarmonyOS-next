"""count.py の出力をまとめて、英単語の一覧 (desktop/data/english_words.tsv) を作る。1 行に 1 語、出てくるサイトの多い順。

  python3 -I build.py part* > ../../desktop/data/english_words.tsv
"""
import argparse
import collections
import re
import sys

# 候補に出さない語 (成人向け・差別的な語)。頭が一致すれば除く
SKIP = re.compile(r'(?i)(porn|sex(?!tant)|xxx|fuck|shit|bitch|pussy|dick(?!e|i)|penis|vagina|dildo|nude|naked|hentai|erot|escort|viagra|cialis|cocaine|nigg|slut|whore|cunt|fagg|rape|casino|poker|jackpot|megaway|betting|slots?$|milf|fetish|(?:net|koni|bee|^m|cloud|ted|uni|^)bet$|betsoft|bettilt|muchbetter|incest|masturb|orgasm|blowjob|anal$|boob|youporn|xvideo|xhamster|pedo|nazi$|hitler)')

# よく使う語のつづり間違い (多くのサイトに出てくるもの)
TYPOS = set('amaozn amazonn andorid andoroid blutooth buletooth goolge twiter twitte twiiter windwos yotube youtub youtubu'.split())


def spelling(forms, total):
    """大文字小文字の書き方を 1 つに決める。forms は 書き方 -> サイトの数"""
    camel = {f: n for f, n in forms.items() if re.search(r'[a-z]', f) and re.search(r'.[A-Z]', f)}
    upper = {f: n for f, n in forms.items() if f.isupper()}
    plain = {f: n for f, n in forms.items() if f not in camel and f not in upper}
    if camel and max(camel.values()) * 10 >= total * 3:    # GitHub・YouTube (Github・Youtube も多い)
        return max(camel, key=camel.get)
    if sum(upper.values()) > sum(plain.values()):          # LINE・HDMI
        return max(upper, key=upper.get)
    low = [f for f in plain if f.islower()]
    # 見出しで頭が大文字になるだけの語 (Design) は小文字に。打つときに大文字で始めれば、大文字で出る
    if low and plain[low[0]] * 10 >= sum(plain.values()) * 3:
        return low[0]
    return max(plain or forms, key=(plain or forms).get)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('parts', nargs='+')
    ap.add_argument('--min', type=int, default=12, help='これより少ないサイトにしか出ない語は入れない')
    a = ap.parse_args()
    sites = collections.defaultdict(set)
    for p in a.parts:
        for line in open(p, encoding='ascii'):
            w, s = line.rstrip('\n').split('\t')
            sites[w].update(s.split())
    words = collections.defaultdict(dict)
    for w, s in sites.items():
        words[w.lower()][w] = s
    out = []
    for key, forms in words.items():
        total = len(set().union(*forms.values()))
        if total < a.min or SKIP.search(key) or key in TYPOS:
            continue
        w = spelling({f: len(s) for f, s in forms.items()}, total)
        # 単語の一覧に要らないもの: 型番 (数字が 2 つ以上)、同じ字の並び (wwww)、母音の無い小文字
        if len(re.findall(r'\d', w)) > 1 or re.search(r'(.)\1\1', key) or (w.islower() and not re.search(r'[aeiouy]', w)):
            continue
        out.append((-total, key, w))
    out.sort()
    sys.stdout.reconfigure(newline='\n')
    for n, _, w in out:
        print(w)
    print(f'{len(out)} 語', file=sys.stderr)


if __name__ == '__main__':
    main()
