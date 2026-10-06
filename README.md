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
