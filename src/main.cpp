#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <optional>
#include <regex>
#include <string>
#include <vector>

#include <wikilib.hpp>

namespace fs = std::filesystem;
using namespace wikilib;

namespace {

constexpr std::array<uint64_t, 4> kSizesMB = {1, 5, 10, 20};
constexpr uint64_t kMB = 1024 * 1024;
// A corpus counts as complete once it reaches this fraction of its limit;
// below it, articles that do not fit are skipped and later ones tried.
constexpr uint64_t kMinFillPercent = 95;

struct DumpFiles {
    std::string date;
    fs::path dump;
    fs::path index;
};

std::vector<std::string> read_languages(const fs::path &path) {
    std::ifstream in(path);
    if (!in)
        throw std::runtime_error("cannot open languages file: " + path.string());
    std::vector<std::string> langs;
    std::string line;
    while (std::getline(in, line)) {
        std::erase_if(line, [](unsigned char c) { return std::isspace(c); });
        if (!line.empty() && line[0] != '#')
            langs.push_back(line);
    }
    return langs;
}

// Finds <lang>wiki-<YYYYMMDD>-pages-articles-multistream.xml.bz2 with its index; newest date wins.
std::optional<DumpFiles> find_dump(const fs::path &wiki_dir, const std::string &lang) {
    const std::regex pattern(lang + R"(wiki-(\d{8})-pages-articles-multistream\.xml\.bz2)");
    std::optional<DumpFiles> best;
    for (const auto &entry: fs::directory_iterator(wiki_dir)) {
        std::smatch m;
        const std::string name = entry.path().filename().string();
        if (!std::regex_match(name, m, pattern))
            continue;
        const std::string date = m[1];
        const fs::path index =
                wiki_dir / (lang + "wiki-" + date + "-pages-articles-multistream-index.txt.bz2");
        if (!fs::exists(index)) {
            std::cerr << "  " << name << ": missing index, skipped\n";
            continue;
        }
        if (!best || date > best->date)
            best = DumpFiles{date, entry.path(), index};
    }
    return best;
}

struct Sink {
    uint64_t limit = 0;
    uint64_t written = 0;
    bool full = false;
    std::ofstream out;
};

// Takes pages chunk by chunk from the beginning of the dump and writes whole
// articles to each sink; articles exceeding the limit are skipped until the
// sink is filled to kMinFillPercent.
bool dump_language(const DumpFiles &files, std::vector<Sink> &sinks) {
    const uint64_t dump_size = fs::file_size(files.dump);
    auto chunker = dump::IndexChunker::from_file(files.index.string(), dump_size,
                                                 dump::IndexLinePolicy::RejectMalformed);
    dump::PageFilter filter;
    filter.namespaces = {{0}};
    filter.include_redirects = false;

    const std::string separator = "\n\n";
    size_t pages = 0;
    dump::IndexChunk chunk;
    while (chunker.next_chunk(chunk)) {
        auto range = std::make_unique<dump::Bz2RangeReader>(files.dump.string(), chunk.start_offset,
                                                            chunk.end_offset);
        if (!range->is_open()) {
            std::cerr << "  error: " << range->error() << '\n';
            return false;
        }
        dump::PageHandler handler(
                std::make_unique<dump::XmlReader>(dump::XmlReader::from_chunk(std::move(range))));
        while (auto page = handler.next_page(filter)) {
            std::string text = output::to_plain_text(page->content());
            if (text.empty())
                continue;
            ++pages;
            for (auto &sink: sinks) {
                if (sink.full)
                    continue;
                const uint64_t needed = text.size() + (sink.written ? separator.size() : 0);
                if (sink.written + needed > sink.limit)
                    continue;
                if (sink.written)
                    sink.out << separator;
                sink.out << text;
                sink.written += needed;
                sink.full = sink.written * 100 >= sink.limit * kMinFillPercent;
            }
            if (std::ranges::all_of(sinks, &Sink::full)) {
                std::cout << "  " << pages << " articles\n";
                return true;
            }
        }
        if (!handler.error().empty()) {
            std::cerr << "  error at offset " << chunk.start_offset << ": " << handler.error() << '\n';
            return false;
        }
    }
    if (!chunker.error().empty()) {
        std::cerr << "  index error: " << chunker.error() << '\n';
        return false;
    }
    std::cout << "  " << pages << " articles (end of dump)\n";
    return true;
}

} // namespace

int main(int argc, char *argv[]) {
    if (argc < 3 || argc > 4) {
        std::cerr << "Usage: " << argv[0] << " <wiki-dump-dir> <output-dir> [languages.txt]\n"
                  << "Writes <output-dir>/<N>MB/<lang>.txt for N in 1, 5, 10, 20.\n";
        return 1;
    }
    const fs::path wiki_dir = argv[1];
    const fs::path out_dir = argv[2];
    const fs::path langs_file = argc == 4 ? fs::path(argv[3]) : fs::path(WIKI2CORPUS_DEFAULT_LANGUAGES);

    try {
        const auto langs = read_languages(langs_file);
        for (const auto mb: kSizesMB)
            fs::create_directories(out_dir / (std::to_string(mb) + "MB"));

        int failures = 0;
        for (const auto &lang: langs) {
            std::cout << lang << ":\n";
            const auto files = find_dump(wiki_dir, lang);
            if (!files) {
                std::cerr << "  no dump found in " << wiki_dir << '\n';
                ++failures;
                continue;
            }
            std::cout << "  " << files->dump.filename().string() << '\n';

            std::vector<Sink> sinks(kSizesMB.size());
            for (size_t i = 0; i < kSizesMB.size(); ++i) {
                sinks[i].limit = kSizesMB[i] * kMB;
                const auto path = out_dir / (std::to_string(kSizesMB[i]) + "MB") / (lang + ".txt");
                sinks[i].out.open(path, std::ios::binary);
                if (!sinks[i].out)
                    throw std::runtime_error("cannot write " + path.string());
            }
            if (!dump_language(*files, sinks))
                ++failures;
        }
        return failures == 0 ? 0 : 2;
    } catch (const std::exception &e) {
        std::cerr << "error: " << e.what() << '\n';
        return 1;
    }
}
