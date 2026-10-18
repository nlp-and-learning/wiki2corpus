# wiki2corpus
Extract plain text from Wikipedia dumps with configurable size limit

Uses [wikilib](https://github.com/nlp-and-learning/wikilib) to read
`<lang>wiki-<date>-pages-articles-multistream.xml.bz2` dumps chunk by chunk
(via the matching `-index.txt.bz2`), starting from the beginning of the dump.
If several dates are present, the newest one is used.

## Build

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j
```

## Usage

```sh
build/dumper <wiki-dump-dir> <output-dir> [languages.txt]
```

For every language listed in `languages.txt` (one code per line) it writes
`<output-dir>/{1,5,10,20}MB/<lang>.txt`. Each file contains whole articles
(main namespace, no redirects) separated by blank lines, and does not exceed
its size limit (MiB). Articles that would exceed the limit are skipped until
the file reaches at least 95% of it.

## Word frequencies

```sh
build/wordfreq [--dict <hunspell-dictionary> [--lemmas-only]] [--coverage <percent>] \
               [--counts] [--name <name>] <corpus.txt> <output-dir>
```

Counts the words of a corpus and writes `<output-dir>/<name>.freq`: one
lower-case word form and its count per line (tab-separated), most frequent
first, after a `#` line with the number of words in the corpus. Words are runs
of letters; an apostrophe between letters belongs to the word, hyphens and
digits split words.

With `--dict` (a hunspell dictionary name such as `pl_PL`, looked up in
`/usr/share/hunspell`, or a path to its `.dic`/`.aff`) it also writes
`<name>.lemma.freq`: the counts of the dictionary entries the forms come from
(hunspell's stem, e.g. "działają" and "działał" both count for "działać").
A form with several stems shares its count among them. Such counts help with
forms a corpus rarely has, like the first person in Wikipedia.
`--lemmas-only` writes only this file.

`--coverage` keeps the files small: only the most frequent entries that
together make up the given percentage of the counts are written, the rest
counts as very rare. For 20 MB of Polish Wikipedia, 98 % keeps 35 thousand
dictionary entries (about 400 KiB, each seen at least 3 times).

`--counts` reads a ready frequency list instead of text, lines `word count`
(e.g. [FrequencyWords](https://github.com/hermitdave/FrequencyWords) from film
subtitles). `--name` sets `<name>` (by default the input's file name without
extension).

Needs the hunspell and ICU development packages. Examples:

```sh
build/wordfreq --dict pl_PL --lemmas-only --coverage 98 corpus/20MB/pl.txt freq
build/wordfreq --counts --name pl --dict pl_PL --lemmas-only --coverage 98 pl_full.txt freq
```

For spelling suggestions, conversational counts (subtitles) did better than
Wikipedia's, whose nouns and third person beat what people type.
