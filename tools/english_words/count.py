"""FineWeb-2 (日本語) の一部を読み、日本語の行に出てくる英単語を、出てきたサイトとともに書き出す。

  python3 -I count.py <ファイルの番号> <行のまとまりの番号> [--groups 40] > part0

1 行に「綴り<TAB>サイトの番号 (ホスト名のハッシュ) を空白で並べたもの」。同じサイトで何度出ても 1 回と数えるので、
決まり文句を並べたサイトに引っ張られない。必要: pip install pyarrow
"""
import argparse
import collections
import hashlib
import io
import re
import subprocess
from urllib.parse import urlsplit

import pyarrow.parquet as pq

URL = 'https://huggingface.co/datasets/HuggingFaceFW/fineweb-2/resolve/main/data/jpn_Jpan/train/000_%05d.parquet'
# 英字で始まる語。前後が URL・メールアドレス・ファイル名・タグの一部らしいものは除く
WORD = re.compile(r'(?<![A-Za-z0-9._/@:&#\\=+%~-])[A-Za-z][A-Za-z0-9]*(?![A-Za-z0-9._/@:\\=%~-]|[&#+])')
JA = re.compile(r'[ぁ-んァ-ヶ一-龥]')
KANA = re.compile(r'[ぁ-ん]')


class Remote(io.RawIOBase):
    """ファイルの要る所だけを取る"""
    def __init__(self, url):
        self.url, self.at = url, 0
        head = subprocess.run(['curl', '-sfL', '--retry', '4', '-r', '0-0', '-D', '-', '-o', '/dev/null', url], capture_output=True, check=True).stdout
        self.size = int(re.findall(rb'(?i)content-range: bytes 0-0/(\d+)', head)[-1])

    def seekable(self): return True
    def readable(self): return True
    def tell(self): return self.at

    def seek(self, n, whence=0):
        self.at = n + (0, self.at, self.size)[whence]
        return self.at

    def read(self, n=-1):
        n = self.size - self.at if n is None or n < 0 else min(n, self.size - self.at)
        if n <= 0:
            return b''
        data = subprocess.run(['curl', '-sfL', '--retry', '4', '-r', f'{self.at}-{self.at + n - 1}', self.url], capture_output=True, check=True).stdout
        self.at += len(data)
        return data


def words(text):
    out = set()
    for line in text.split('\n'):
        # 英語だけの行・見出し・メニューは使わない: ひらがなが 5 字以上あり、英字より日本語の字の方が多い行だけ
        if len(KANA.findall(line)) < 5 or len(JA.findall(line)) < len(re.findall(r'[A-Za-z]', line)):
            continue
        out.update(w for w in WORD.findall(line) if 4 <= len(w) <= 20)
    return out


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('file', type=int)
    ap.add_argument('group', type=int)
    ap.add_argument('--groups', type=int, default=40)
    a = ap.parse_args()
    sites = collections.defaultdict(set)
    f = pq.ParquetFile(Remote(URL % a.file))
    for g in range(a.group, min(a.group + a.groups, f.num_row_groups)):
        t = f.read_row_group(g, columns=['text', 'url'])
        for text, url in zip(t['text'].to_pylist(), t['url'].to_pylist()):
            host = (urlsplit(url).hostname or '').removeprefix('www.')
            h = hashlib.blake2b(host.encode(), digest_size=5).hexdigest()
            for w in words(text):
                sites[w].add(h)
    for w, s in sites.items():
        print(w + '\t' + ' '.join(s))


if __name__ == '__main__':
    main()
