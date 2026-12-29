# 英語の予測の語の一覧 (english_words.tsv) の作り方

英単語の頭を打ったとき (`Git`) に続きの語 (GitHub) を候補に出すための、英単語の一覧です。1 行に 1 語、よく使う順に並んでいます。
行を足す・消す・並べ替えるだけで直せます。使い方は `desktop/core/english_words.h`、候補に足す所は `desktop/core/composer.cpp` の `add_english` にあります。

FineWeb-2 の日本語 (ウェブの文章) のうち、日本語の行に出てくる英単語を数えました。同じサイトで何度出ても 1 回と数えます。

## 作り方

```bash
pip install pyarrow
for i in $(seq 0 7); do python3 -I count.py $((i*4)) $((i*300+20)) --groups 110 > part$i; done   # 約 88 万ページ
python3 -I build.py part* > ../../desktop/data/english_words.tsv
```

12 より少ないサイトにしか出ない語・よく使う語のつづり間違い・成人向けや賭け事などの語は入れていません。

## ライセンス

一覧とこのフォルダのコードは MIT です。元の FineWeb-2 は ODC-By 1.0 なので、使ったことを `DATA_SOURCES.md` と `desktop/windows/LICENSE.txt` に書いています。
