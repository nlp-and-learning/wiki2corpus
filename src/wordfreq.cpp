#include <algorithm>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

#include <hunspell.hxx>
#include <unicode/uchar.h>
#include <unicode/ucnv.h>
#include <unicode/utf8.h>

namespace fs = std::filesystem;

namespace {

constexpr const char *kHunspellDir = "/usr/share/hunspell";

bool is_word_char(UChar32 c) {
    return u_hasBinaryProperty(c, UCHAR_ALPHABETIC) || (U_GET_GC_MASK(c) & U_GC_M_MASK);
}

bool is_apostrophe(UChar32 c) {
    return c == U'\'' || c == U'’';
}

void append_utf8(std::string &out, UChar32 c) {
    char buf[U8_MAX_LENGTH];
    int32_t len = 0;
    U8_APPEND_UNSAFE(buf, len, c);
    out.append(buf, len);
}

// Words are runs of letters (and combining marks); an apostrophe between two
// letters belongs to the word ("don't", "l'homme"), hyphens and digits split.
template<typename Fn>
void for_each_word(const std::string &line, Fn &&fn) {
    const auto *s = reinterpret_cast<const uint8_t *>(line.data());
    const auto n = static_cast<int32_t>(line.size());
    std::string word;
    int32_t i = 0;
    while (i < n) {
        UChar32 c;
        U8_NEXT(s, i, n, c);
        if (c >= 0 && is_word_char(c)) {
            append_utf8(word, c);
            continue;
        }
        if (c >= 0 && is_apostrophe(c) && !word.empty() && i < n) {
            int32_t j = i;
            UChar32 next;
            U8_NEXT(s, j, n, next);
            if (next >= 0 && is_word_char(next)) {
                word += '\'';
                continue;
            }
        }
        if (!word.empty()) {
            fn(word);
            word.clear();
        }
    }
    if (!word.empty())
        fn(word);
}

std::string to_lower(const std::string &word) {
    const auto *s = reinterpret_cast<const uint8_t *>(word.data());
    const auto n = static_cast<int32_t>(word.size());
    std::string out;
    out.reserve(word.size());
    int32_t i = 0;
    while (i < n) {
        UChar32 c;
        U8_NEXT(s, i, n, c);
        if (c >= 0)
            append_utf8(out, u_tolower(c));
    }
    return out;
}

// Converts between UTF-8 and the dictionary's encoding; words the dictionary's
// code page cannot store are not converted.
class Codec {
public:
    explicit Codec(const std::string &encoding) {
        if (encoding.empty() || ucnv_compareNames(encoding.c_str(), "UTF-8") == 0)
            return;
        UErrorCode status = U_ZERO_ERROR;
        m_conv = ucnv_open(encoding.c_str(), &status);
        if (U_FAILURE(status))
            throw std::runtime_error("unknown dictionary encoding: " + encoding);
        ucnv_setFromUCallBack(m_conv, UCNV_FROM_U_CALLBACK_STOP, nullptr, nullptr, nullptr, &status);
        ucnv_setToUCallBack(m_conv, UCNV_TO_U_CALLBACK_STOP, nullptr, nullptr, nullptr, &status);
    }
    ~Codec() {
        if (m_conv)
            ucnv_close(m_conv);
    }
    Codec(const Codec &) = delete;
    Codec &operator=(const Codec &) = delete;

    std::optional<std::string> from_utf8(const std::string &text) const {
        return convert(text, false);
    }
    std::optional<std::string> to_utf8(const std::string &text) const {
        return convert(text, true);
    }

private:
    std::optional<std::string> convert(const std::string &text, bool toUtf8) const {
        if (!m_conv)
            return text;
        UErrorCode status = U_ZERO_ERROR;
        std::string out(text.size() * 4 + 4, '\0');
        int32_t len;
        if (toUtf8)
            len = ucnv_toAlgorithmic(UCNV_UTF8, m_conv, out.data(), static_cast<int32_t>(out.size()),
                                     text.data(), static_cast<int32_t>(text.size()), &status);
        else
            len = ucnv_fromAlgorithmic(m_conv, UCNV_UTF8, out.data(), static_cast<int32_t>(out.size()),
                                       text.data(), static_cast<int32_t>(text.size()), &status);
        if (U_FAILURE(status))
            return std::nullopt;
        out.resize(len);
        return out;
    }

    UConverter *m_conv = nullptr;
};

// "pl_PL" is looked up in /usr/share/hunspell; a path may be given with or
// without the .dic/.aff extension.
std::pair<fs::path, fs::path> dictionary_files(const std::string &name) {
    fs::path base = name;
    if (base.extension() == ".dic" || base.extension() == ".aff")
        base.replace_extension();
    if (!base.has_parent_path())
        base = fs::path(kHunspellDir) / base;
    fs::path aff = base, dic = base;
    aff += ".aff";
    dic += ".dic";
    if (!fs::exists(aff) || !fs::exists(dic))
        throw std::runtime_error("no hunspell dictionary " + base.string() + ".{aff,dic}");
    return {aff, dic};
}

// Writes the most frequent entries whose counts together reach `coverage`
// percent of all counts; the rest is left out as very rare.
template<typename Count>
void write_counts(const fs::path &path, const std::string &header,
                  const std::unordered_map<std::string, Count> &counts, double coverage) {
    std::vector<std::pair<std::string, uint64_t>> rows;
    rows.reserve(counts.size());
    uint64_t total = 0;
    for (const auto &[word, count]: counts) {
        const auto rounded = std::max<uint64_t>(std::llround(static_cast<double>(count)), 1);
        rows.emplace_back(word, rounded);
        total += rounded;
    }
    std::ranges::sort(rows, [](const auto &a, const auto &b) {
        return a.second != b.second ? a.second > b.second : a.first < b.first;
    });
    const double wanted = static_cast<double>(total) * coverage / 100.0;
    size_t kept = 0;
    for (uint64_t sum = 0; kept < rows.size() && static_cast<double>(sum) < wanted; ++kept)
        sum += rows[kept].second;
    rows.resize(kept);

    std::ofstream out(path, std::ios::binary);
    if (!out)
        throw std::runtime_error("cannot write " + path.string());
    out << header;
    for (const auto &[word, count]: rows)
        out << word << '\t' << count << '\n';
    std::cout << "  " << path.string() << ": " << rows.size() << " entries\n";
}

} // namespace

int main(int argc, char *argv[]) {
    std::string dict;
    std::string name;
    double coverage = 100.0;
    bool lemmas_only = false;
    bool counts_input = false;
    bool usage_error = false;
    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        if (arg == "--dict" && i + 1 < argc) {
            dict = argv[++i];
        } else if (arg == "--name" && i + 1 < argc) {
            name = argv[++i];
        } else if (arg == "--counts") {
            counts_input = true;
        } else if (arg == "--coverage" && i + 1 < argc) {
            try {
                coverage = std::stod(argv[++i]);
            } catch (const std::exception &) {
                usage_error = true;
            }
            usage_error = usage_error || coverage <= 0 || coverage > 100;
        } else if (arg == "--lemmas-only") {
            lemmas_only = true;
        } else {
            args.push_back(arg);
        }
    }
    if (usage_error || args.size() != 2 || (lemmas_only && dict.empty())) {
        std::cerr << "Usage: " << argv[0]
                  << " [--dict <hunspell-dictionary> [--lemmas-only]] [--coverage <percent>]\n"
                  << "       [--counts] [--name <name>] <corpus.txt> <output-dir>\n"
                  << "Writes <output-dir>/<name>.freq (lower-case word forms with their counts) and,\n"
                  << "with --dict (e.g. pl_PL), <output-dir>/<name>.lemma.freq: the counts of the\n"
                  << "dictionary entries the forms come from (hunspell stem; a form with several\n"
                  << "stems shares its count among them). --lemmas-only skips <name>.freq.\n"
                  << "--coverage keeps only the most frequent entries that together make up this\n"
                  << "percentage of the counts (e.g. 98); the rest counts as very rare.\n"
                  << "--counts reads a frequency list instead of text: lines \"word count\".\n"
                  << "<name> is the input's file name without extension unless --name gives it.\n";
        return 1;
    }
    const fs::path corpus = args[0];
    const fs::path out_dir = args[1];

    try {
        std::ifstream in(corpus, std::ios::binary);
        if (!in)
            throw std::runtime_error("cannot open " + corpus.string());
        std::unordered_map<std::string, uint64_t> spellings;
        uint64_t tokens = 0;
        std::string line;
        while (std::getline(in, line)) {
            if (counts_input) {
                // "word count": the count is the last field.
                const auto end = line.find_last_not_of(" \t\r");
                const auto space = end == std::string::npos ? end : line.find_last_of(" \t", end);
                if (space == std::string::npos || space == 0)
                    continue;
                uint64_t count = 0;
                try {
                    count = std::stoull(line.substr(space + 1, end - space));
                } catch (const std::exception &) {
                    continue;
                }
                for_each_word(line.substr(0, space), [&](const std::string &word) {
                    spellings[word] += count;
                    tokens += count;
                });
                continue;
            }
            for_each_word(line, [&](const std::string &word) {
                ++spellings[word];
                ++tokens;
            });
        }
        std::cout << corpus.filename().string() << ": " << tokens << " words, " << spellings.size()
                  << " spellings\n";

        fs::create_directories(out_dir);
        if (name.empty())
            name = corpus.stem().string();
        const std::string source = "# " + std::to_string(tokens) + " words in " + corpus.filename().string();

        if (!lemmas_only) {
            std::unordered_map<std::string, uint64_t> forms;
            for (const auto &[word, count]: spellings)
                forms[to_lower(word)] += count;
            write_counts(out_dir / (name + ".freq"), source + "\n", forms, coverage);
        }

        if (!dict.empty()) {
            const auto [aff, dic] = dictionary_files(dict);
            Hunspell hunspell(aff.c_str(), dic.c_str());
            const Codec codec(hunspell.get_dict_encoding());
            std::unordered_map<std::string, double> lemmas;
            uint64_t known = 0;
            // Original spellings, so that names keep the capital the dictionary wants.
            for (const auto &[word, count]: spellings) {
                const auto encoded = codec.from_utf8(word);
                if (!encoded)
                    continue;
                std::vector<std::string> stems;
                for (const auto &stem: hunspell.stem(*encoded))
                    if (auto utf8 = codec.to_utf8(stem))
                        stems.push_back(std::move(*utf8));
                if (stems.empty())
                    continue;
                known += count;
                for (const auto &stem: stems)
                    lemmas[stem] += static_cast<double>(count) / static_cast<double>(stems.size());
            }
            std::cout << "  " << known * 100 / std::max<uint64_t>(tokens, 1) << "% of words known to "
                      << dic.stem().string() << '\n';
            write_counts(out_dir / (name + ".lemma.freq"),
                         source + ", " + std::to_string(known) + " known to " + dic.stem().string() + "\n",
                         lemmas, coverage);
        }
        return 0;
    } catch (const std::exception &e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
