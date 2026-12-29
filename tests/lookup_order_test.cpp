// Ordering of distinct expression+reading candidates in Lookup::lookup
// (bee-san/hachidori#575). A name such as 神原 reads かんばら in the caller's
// top-priority dictionaries (JP Wikipedia Proper Nouns, VNDB Names) and かみはら
// in the bottom one (Pixiv). A surface-form corpus frequency (CC100) stores one
// value for the surface 神原 with no reading, so it is handed to every reading:
// the frequency comparison ties and cannot separate the readings.
//
// The comparator must then fall through to the caller's dictionary order, as
// Yomitan ranks dictionaryIndex after frequencyOrder and before score
// (yomidevs/yomitan@67db60d), so the reading from the dictionary the caller
// ranked highest comes first. This test imports tiny synthetic dictionaries and
// checks that order under the user's explicit ascending surface-frequency sort,
// under Auto (no sort dictionary, which goes straight to dictionary order), and
// reversed; and that a per-reading frequency that genuinely separates the
// readings still outranks dictionary order. Last, it checks NekoPara's cat speech
// (LookupOptions::neko_speech): off by default, and when on, used only where it
// reads further than every ordinary reading.
#include "hoshidicts/deinflector.hpp"
#include "hoshidicts/importer.hpp"
#include "hoshidicts/lookup.hpp"
#include "hoshidicts/query.hpp"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <string>
#include <utility>
#include <vector>

namespace {

uint32_t crc32(const std::string& data) {
  uint32_t crc = 0xFFFFFFFFu;
  for (unsigned char c : data) {
    crc ^= c;
    for (int i = 0; i < 8; ++i) {
      crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
  }
  return ~crc;
}

template <typename T>
void put(std::string& out, T value) {
  char buf[sizeof(T)];
  std::memcpy(buf, &value, sizeof(T));
  out.append(buf, sizeof(T));
}

// A stored (method 0) ZIP: local headers, then the central directory, then EOCD.
std::string build_zip(const std::vector<std::pair<std::string, std::string>>& files) {
  std::string out;
  std::string central;
  for (const auto& [name, data] : files) {
    const uint32_t offset = static_cast<uint32_t>(out.size());
    const uint32_t crc = crc32(data);
    const uint32_t size = static_cast<uint32_t>(data.size());
    put<uint32_t>(out, 0x04034b50);
    put<uint16_t>(out, 20);
    put<uint16_t>(out, 0);
    put<uint16_t>(out, 0);  // stored
    put<uint16_t>(out, 0);
    put<uint16_t>(out, 0);
    put<uint32_t>(out, crc);
    put<uint32_t>(out, size);
    put<uint32_t>(out, size);
    put<uint16_t>(out, static_cast<uint16_t>(name.size()));
    put<uint16_t>(out, 0);
    out += name;
    out += data;

    put<uint32_t>(central, 0x02014b50);
    put<uint16_t>(central, 20);
    put<uint16_t>(central, 20);
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint32_t>(central, crc);
    put<uint32_t>(central, size);
    put<uint32_t>(central, size);
    put<uint16_t>(central, static_cast<uint16_t>(name.size()));
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint16_t>(central, 0);
    put<uint32_t>(central, 0);
    put<uint32_t>(central, offset);
    central += name;
  }
  const uint32_t central_offset = static_cast<uint32_t>(out.size());
  out += central;
  put<uint32_t>(out, 0x06054b50);
  put<uint16_t>(out, 0);
  put<uint16_t>(out, 0);
  put<uint16_t>(out, static_cast<uint16_t>(files.size()));
  put<uint16_t>(out, static_cast<uint16_t>(files.size()));
  put<uint32_t>(out, static_cast<uint32_t>(central.size()));
  put<uint32_t>(out, central_offset);
  put<uint16_t>(out, 0);
  return out;
}

int failures = 0;

void check(bool ok, const std::string& what) {
  if (!ok) {
    ++failures;
    std::fprintf(stderr, "FAIL: %s\n", what.c_str());
  }
}

// Imports a one-component dictionary archive into out_dir and returns the folder
// the importer wrote it to.
std::string import_dict(const std::filesystem::path& root, const std::filesystem::path& out_dir,
                        const std::string& title, const std::vector<std::pair<std::string, std::string>>& files) {
  const std::string zip = build_zip(files);
  const std::filesystem::path zip_path = root / (title + ".zip");
  {
    std::ofstream f(zip_path, std::ios::binary);
    f.write(zip.data(), static_cast<std::streamsize>(zip.size()));
  }
  const auto result = dictionary_importer::import(zip_path.string(), out_dir.string());
  check(result.success, "import " + title + ": " + result.error);
  return (out_dir / result.summary.title).string();
}

// A one-term term dictionary: 神原 with the given reading and gloss.
std::vector<std::pair<std::string, std::string>> term_dict(const std::string& title, const std::string& reading,
                                                           const std::string& gloss) {
  const std::string index = R"({"title":")" + title + R"(","format":3,"revision":"1"})";
  const std::string bank = R"([["神原",")" + reading + R"(","","",0,[")" + gloss + R"("],0,""]])";
  return {{"index.json", index}, {"term_bank_1.json", bank}};
}

// The readings a lookup returns for 神原, in order.
std::vector<std::string> readings(const Lookup& lookup, const LookupOptions& options) {
  std::vector<std::string> out;
  for (const auto& result : lookup.lookup("神原", 32, 16, options)) {
    out.push_back(result.term.reading);
  }
  return out;
}

bool same(const std::vector<std::string>& got, const std::vector<std::string>& want) { return got == want; }

std::string join(const std::vector<std::string>& v) {
  std::string out = "[";
  for (size_t i = 0; i < v.size(); ++i) {
    if (i) out += ", ";
    out += v[i];
  }
  return out + "]";
}

}  // namespace

int main() {
  const std::filesystem::path root =
      std::filesystem::temp_directory_path() / ("hoshidicts-lookup-order-test-" + std::to_string(std::random_device{}()));
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(root);
  const std::filesystem::path out_dir = root / "out";
  std::filesystem::create_directories(out_dir);

  Deinflector deinflector;

  // --- The #575 case: a surface frequency ties the readings. -----------------
  {
    // かんばら lives in the two top-priority dictionaries, かみはら in the bottom one.
    const std::string wiki = import_dict(root, out_dir, "wiki-proper-nouns",
                                         term_dict("wiki-proper-nouns", "かんばら", "Kanbara (surname)"));
    const std::string vndb =
        import_dict(root, out_dir, "vndb-names", term_dict("vndb-names", "かんばら", "VNDB name"));
    const std::string pixiv =
        import_dict(root, out_dir, "pixiv", term_dict("pixiv", "かみはら", "A Japanese surname."));
    // A reading-less surface frequency: one rank for the surface 神原, so both
    // readings read it. rank-based so Auto and Ascending both sort ascending.
    const std::string freq = import_dict(
        root, out_dir, "surface-frequency",
        {{"index.json", R"({"title":"surface-frequency","format":3,"revision":"1","frequencyMode":"rank-based"})"},
         {"term_meta_bank_1.json", R"([["神原","freq",{"value":8988,"displayValue":"8988"}]])"}});

    DictionaryQuery query;
    check(query.add_term_dict(wiki), "add wiki");
    check(query.add_term_dict(vndb), "add vndb");
    check(query.add_term_dict(pixiv), "add pixiv");
    check(query.add_freq_dict(freq), "add surface frequency");
    // The caller's priority: Wikipedia, then VNDB, then Pixiv.
    check(query.set_dict_order({wiki, vndb, pixiv}), "set dict order");

    Lookup lookup(query, deinflector);

    // The user's own setting: an explicit ascending sort by the surface
    // frequency. The tie resolves to the top dictionary's reading.
    LookupOptions ascending;
    ascending.frequency_order = LookupFrequencyOrder::Ascending;
    ascending.frequency_dictionary = "surface-frequency";
    const auto asc = readings(lookup, ascending);
    check(same(asc, {"かんばら", "かみはら"}),
          "explicit ascending surface frequency: expected [かんばら, かみはら], got " + join(asc));

    // Auto (no sort dictionary) goes straight to dictionary order, as Yomitan
    // does when no sort frequency dictionary is set.
    LookupOptions automatic;
    automatic.frequency_order = LookupFrequencyOrder::Auto;
    const auto aut = readings(lookup, automatic);
    check(same(aut, {"かんばら", "かみはら"}), "auto: expected [かんばら, かみはら], got " + join(aut));

    // Reversing the caller's dictionary order reverses the tie, so the order is
    // the dictionaries' and not a fixed reading or insertion order. Both the
    // explicit sort and Auto follow it.
    check(query.set_dict_order({pixiv, vndb, wiki}), "reverse dict order");
    const auto asc_rev = readings(lookup, ascending);
    check(same(asc_rev, {"かみはら", "かんばら"}),
          "reversed priority, explicit ascending: expected [かみはら, かんばら], got " + join(asc_rev));
    const auto aut_rev = readings(lookup, automatic);
    check(same(aut_rev, {"かみはら", "かんばら"}),
          "reversed priority, auto: expected [かみはら, かんばら], got " + join(aut_rev));
  }

  // --- A frequency that separates the readings still outranks dictionary order.
  {
    const std::filesystem::path out2 = root / "out2";
    std::filesystem::create_directories(out2);
    // かんばら is top priority, かみはら is bottom; but the frequency rates かみはら
    // (100) far more common than かんばら (90000, rank-based: larger is rarer).
    const std::string top =
        import_dict(root, out2, "sep-top", term_dict("sep-top", "かんばら", "top-priority reading"));
    const std::string bottom =
        import_dict(root, out2, "sep-bottom", term_dict("sep-bottom", "かみはら", "bottom-priority reading"));
    const std::string freq = import_dict(
        root, out2, "per-reading-frequency",
        {{"index.json",
          R"({"title":"per-reading-frequency","format":3,"revision":"1","frequencyMode":"rank-based"})"},
         {"term_meta_bank_1.json",
          R"([["神原","freq",{"reading":"かみはら","frequency":{"value":100,"displayValue":"100"}}],)"
          R"(["神原","freq",{"reading":"かんばら","frequency":{"value":90000,"displayValue":"90000"}}]])"}});

    DictionaryQuery query;
    check(query.add_term_dict(top), "add sep-top");
    check(query.add_term_dict(bottom), "add sep-bottom");
    check(query.add_freq_dict(freq), "add per-reading frequency");
    check(query.set_dict_order({top, bottom}), "set sep dict order");

    Lookup lookup(query, deinflector);
    LookupOptions ascending;
    ascending.frequency_order = LookupFrequencyOrder::Ascending;
    ascending.frequency_dictionary = "per-reading-frequency";
    const auto got = readings(lookup, ascending);
    check(same(got, {"かみはら", "かんばら"}),
          "a per-reading frequency keeps the more common reading first across dictionary order: "
          "expected [かみはら, かんばら], got " +
              join(got));
  }

  // --- NekoPara cat speech (LookupOptions::neko_speech, off by default): when on,
  // read only where it reads further than every ordinary reading. ---------------
  {
    const std::filesystem::path out3 = root / "out3";
    std::filesystem::create_directories(out3);
    // こんじゃく, こんだく, なあ and まあ are what にゃ -> じゃ/だ/な/ま would make of
    // the ordinary words こんにゃく and にゃあ.
    const std::string long_nande = "にゃんであいうえおかきくけこさしすせそ";  // 19 code points
    const std::string long_dekinyai = "できにゃいあいうえおかきくけこさし";    // 17 code points
    // A long key that only cat speech reaches: its な is にゃ in the input, past scan_length.
    const std::string long_na = "あいうえおかきくなあいうえおかきく";          // 17 code points
    const std::string long_na_input = "あいうえおかきくにゃあいうえおかきく";  // 18 code points
    const std::string bank =
        R"([["蒟蒻","こんにゃく","","",0,["konnyaku"],1,""],)"
        R"(["コンニャク","コンニャク","","",0,["konnyaku, in katakana"],2,""],)"
        R"(["今昔","こんじゃく","","",0,["past and present"],3,""],)"
        R"(["混濁","こんだく","","",0,["turbidity"],4,""],)"
        R"(["にゃあ","にゃあ","","",0,["meow"],5,""],)"
        R"(["なあ","なあ","","",0,["hey"],6,""],)"
        R"(["まあ","まあ","","",0,["well"],7,""],)"
        R"(["出来る","できる","","v1",0,["to be able"],8,""],)"
        R"(["出来","でき","","",0,["workmanship"],9,""],)"
        R"(["そんな","そんな","","",0,["such"],10,""],)"
        R"(["損","そん","","",0,["loss"],11,""],)"
        R"(["なんで","なんで","","",0,["why"],12,""],)"
        R"(["そんなに","そんなに","","",0,["so much"],15,""],)"
        R"(["凝る","こる","","v5",0,["to be absorbed in"],16,""],)"
        // Long keys, found only by the scan past scan_length.
        R"([")" + long_nande + R"(",")" + long_nande + R"(","","",0,["long"],13,""],)"
        R"([")" + long_dekinyai + R"(",")" + long_dekinyai + R"(","","",0,["long"],14,""],)"
        R"([")" + long_na + R"(",")" + long_na + R"(","","",0,["long"],17,""]])";
    const std::string dict = import_dict(
        root, out3, "neko",
        {{"index.json", R"({"title":"neko","format":3,"revision":"1"})"}, {"term_bank_1.json", bank}});
    DictionaryQuery query;
    check(query.add_term_dict(dict), "add neko dictionary");
    Lookup lookup(query, deinflector);
    LookupOptions neko_on;
    neko_on.neko_speech = true;
    const auto expressions = [&](const std::string& text, const LookupOptions& options) {
      std::vector<std::string> out;
      for (const auto& result : lookup.lookup(text, 32, 16, options)) {
        out.push_back(result.term.expression + (result.trace.empty() || result.trace[0].name != Deinflector::neko_speech
                                                    ? ""
                                                    : "*"));
      }
      return out;
    };

    // Off (the default): no cat speech, whatever the text.
    for (const auto* text : {"できにゃい", "そんにゃ", "こんにゃく", "こんにゃくって", "にゃあ", "にゃあって"}) {
      for (const auto& expression : expressions(text, {})) {
        check(expression.back() != '*', std::string(text) + ": neko speech result with the option off: " + expression);
      }
    }
    const auto dekinyai_off = lookup.lookup("できにゃい", 32, 16);
    check(!dekinyai_off.empty() && dekinyai_off[0].term.expression == "出来る" && dekinyai_off[0].matched == "できにゃ",
          "できにゃい, off: expected 出来る over できにゃ (-ゃ -ねば) first");

    // On: ordinary words with にゃ keep exactly their ordinary results.
    const auto konnyaku = expressions("こんにゃく", neko_on);
    check(same(konnyaku, {"蒟蒻", "コンニャク"}), "こんにゃく: expected [蒟蒻, コンニャク], got " + join(konnyaku));
    const auto meow = expressions("にゃあ", neko_on);
    check(same(meow, {"にゃあ"}), "にゃあ: expected [にゃあ], got " + join(meow));

    // On: cat speech reads further than any ordinary reading, so it comes first.
    const auto dekinyai = lookup.lookup("できにゃい", 32, 16, neko_on);
    check(!dekinyai.empty() && dekinyai[0].term.expression == "出来る" && dekinyai[0].matched == "できにゃい" &&
              dekinyai[0].trace.size() == 2 && dekinyai[0].trace[0].name == Deinflector::neko_speech &&
              dekinyai[0].trace[1].name == "negative",
          "できにゃい, on: expected 出来る over the whole input by neko speech -> negative");
    const auto sonnya = expressions("そんにゃ", neko_on);
    check(same(sonnya, {"そんな*", "損"}), "そんにゃ, on: expected [そんな*, 損], got " + join(sonnya));
    // Every prefix longer than the ordinary matches counts, not only the longest
    // cat-speech one: そんにゃに gives そんなに and そんな.
    const auto sonnyani = expressions("そんにゃに", neko_on);
    check(same(sonnyani, {"そんなに*", "そんな*", "損"}),
          "そんにゃに, on: expected [そんなに*, そんな*, 損], got " + join(sonnyani));
    // Every processed variant is read: こんにゃくって gives 凝る through the variant
    // with っ removed (こんにゃくて), a documented limit on ordinary text.
    const auto konnyakutte = expressions("こんにゃくって", neko_on);
    check(std::ranges::find(konnyakutte, std::string("凝る*")) != konnyakutte.end(),
          "こんにゃくって, on: expected 凝る* among " + join(konnyakutte));
    // Katakana is read through its hiragana variant, whose preprocessing step the
    // result keeps.
    const auto katakana = lookup.lookup("デキニャイ", 32, 16, neko_on);
    check(!katakana.empty() && katakana[0].term.expression == "出来る" && katakana[0].trace.size() == 2 &&
              katakana[0].trace[0].name == Deinflector::neko_speech && katakana[0].preprocessor_steps > 0,
          "デキニャイ, on: expected 出来る by neko speech through a preprocessed variant first");

    // On, long keys: the long-key scan's ordinary match reads the whole input, so
    // no cat speech counts, and the shorter ordinary readings stay as they are
    // (出来る over できにゃ by -ゃ). Both lists equal the option-off ones.
    for (const auto& text : {long_nande, long_dekinyai}) {
      const auto on = expressions(text, neko_on);
      const auto off = expressions(text, {});
      check(same(on, off), "long key " + text + ": on " + join(on) + " differs from off " + join(off));
    }
    const auto long_off = expressions(long_dekinyai, {});
    check(same(long_off, {long_dekinyai, "出来る", "出来"}),
          "long key " + long_dekinyai + ": expected [" + long_dekinyai + ", 出来る, 出来], got " + join(long_off));
    const auto nande = expressions(long_nande, neko_on);
    check(same(nande, {long_nande}), "long key " + long_nande + ": expected [" + long_nande + "], got " + join(nande));
    // Cat speech reads the long-key scan's prefixes too.
    const auto long_na_on = expressions(long_na_input, neko_on);
    check(same(long_na_on, {long_na + "*"}), "long key by cat speech: expected [" + long_na + "*], got " + join(long_na_on));
    check(expressions(long_na_input, {}).empty(), "long key by cat speech, off: expected no result");
  }

  // --- Terms only frequency and pitch dictionaries have
  // (LookupOptions::metadata_only_terms, off by default, bee-san/hachidori#620).
  // When on, a frequency or pitch row keyed by text that needs no deinflection
  // is a term without glossaries, unless a term with glossaries is that text
  // with that reading. It comes after the terms with glossaries that read as
  // far, so it is first only where it reads further than all of them
  // (bee-san/hachidori#658). ----------------------------------------------------
  {
    const std::filesystem::path out4 = root / "out4";
    std::filesystem::create_directories(out4);
    const std::string defined = import_dict(
        root, out4, "defined",
        {{"index.json", R"({"title":"defined","format":3,"revision":"1"})"},
         {"term_bank_1.json",
          R"([["東京","とうきょう","","",0,["Tokyo"],1,""],)"
          R"(["事","こと","","",0,["thing"],2,""],)"
          R"(["食べる","たべる","","v1",0,["to eat"],3,""],)"
          // Six terms read た that tie on every key.
          R"(["田","た","","",0,["rice field"],4,""],["他","た","","",0,["other"],5,""],)"
          R"(["多","た","","",0,["many"],6,""],["太","た","","",0,["fat"],7,""],)"
          R"(["汰","た","","",0,["select"],8,""],["打","た","","",0,["hit"],9,""],)"
          // A name without a reading, as JMnedict stores names (hachidori#658).
          R"(["銃五","","","",0,["Jūgo, a surname"],10,""],)"
          R"(["日本","にほん","","",0,["Japan"],11,""],["日本語","にほんご","","",0,["Japanese"],12,""],)"
          R"(["日","ひ","","",0,["day"],13,""],)"
          // Two senses in one dictionary, the higher score second in the bank.
          R"(["二義語","にぎご","","",0,["first sense"],14,""],["二義語","にぎご","","",5,["second sense"],15,""]])"}});
    // 重複語's two readings are listed against both their lexical order and
    // their ranks, so each order a test expects is the one it names.
    const std::string frequency = import_dict(
        root, out4, "meta-frequency",
        {{"index.json", R"({"title":"meta-frequency","format":3,"revision":"1","frequencyMode":"rank-based"})"},
         {"term_meta_bank_1.json",
          R"([["東京タワー","freq",{"reading":"とうきょうタワー","frequency":{"value":5000,"displayValue":"5000"}}],)"
          R"(["東京","freq",{"reading":"とうきょう","frequency":{"value":100,"displayValue":"100"}}],)"
          R"(["こと","freq",{"value":15,"displayValue":"15㋕"}],)"
          R"(["ぴえん","freq",{"value":30000,"displayValue":"30000"}],)"
          R"(["ぴえんぱおん","freq",{"value":90000,"displayValue":"90000"}],)"
          R"(["ググる","freq",{"value":20000,"displayValue":"20000"}],)"
          R"(["トウキョウ","freq",{"value":70000,"displayValue":"70000"}],)"
          R"(["たかだ","freq",{"value":147490,"displayValue":"147490"}],)"
          R"(["重複語","freq",{"reading":"ちょうふくご","frequency":{"value":60000,"displayValue":"60000"}}],)"
          R"(["重複語","freq",{"reading":"じゅうふくご","frequency":{"value":40000,"displayValue":"40000"}}],)"
          // Readings no term dictionary gives these defined expressions, and a
          // row without a reading, which every reading of 日本 shares.
          R"(["銃五","freq",{"reading":"じゅうご","frequency":{"value":12000,"displayValue":"12000"}}],)"
          R"(["日本","freq",{"reading":"にほん","frequency":{"value":200,"displayValue":"200"}}],)"
          R"(["日本","freq",{"reading":"にっぽん","frequency":{"value":4000,"displayValue":"4000"}}],)"
          R"(["日本","freq",{"value":300,"displayValue":"300"}],)"
          R"(["日","freq",{"value":50,"displayValue":"50"}]])"},
         // A kanji frequency is not a term frequency.
         {"kanji_meta_bank_1.json", R"([["鰯","freq",{"value":2000,"displayValue":"2000"}]])"}});
    const std::string pitch = import_dict(
        root, out4, "meta-pitch",
        {{"index.json", R"({"title":"meta-pitch","format":3,"revision":"1"})"},
         {"term_meta_bank_1.json",
          R"([["東京タワー","pitch",{"reading":"とうきょうタワー","pitches":[{"position":5}]}],)"
          R"(["重複語","pitch",{"reading":"じゅうふくご","pitches":[{"position":0}]}],)"
          R"(["銃五","pitch",{"reading":"じゅうご","pitches":[{"position":1}]}],)"
          R"(["寿限無","ipa",{"reading":"じゅげむ","transcriptions":[{"ipa":"dʑɯɡemɯ"}]}]])"}});
    DictionaryQuery query;
    check(query.add_term_dict(defined), "add defined");
    check(query.add_freq_dict(frequency), "add meta-frequency");
    check(query.add_pitch_dict(pitch), "add meta-pitch");
    Lookup lookup(query, deinflector);
    LookupOptions on;
    on.metadata_only_terms = true;
    // Each result as expression/reading, with * when it has no glossaries.
    const auto terms = [](const std::vector<LookupResult>& results) {
      std::vector<std::string> out;
      for (const auto& result : results) {
        out.push_back(result.term.expression + "/" + result.term.reading + (result.term.glossaries.empty() ? "*" : ""));
      }
      return out;
    };
    const auto find = [&](const std::string& text, const LookupOptions& options) {
      return terms(lookup.lookup(text, 32, 16, options));
    };

    // Off (the default): only terms with glossaries, whatever the metadata.
    const std::vector<std::pair<std::string, std::vector<std::string>>> off_cases = {
        {"東京タワー", {"東京/とうきょう"}}, {"ぴえん", {}}, {"ぴえんぱおん", {}}, {"ググる", {}},
        {"重複語", {}}, {"寿限無", {}}, {"こと", {"事/こと"}}, {"トウキョウ", {"東京/とうきょう"}}};
    for (const auto& [text, want] : off_cases) {
      const auto got = find(text, {});
      check(same(got, want), text + ", off: expected " + join(want) + ", got " + join(got));
    }

    // On: a metadata-only term that reads further than every defined one comes
    // first, with both dictionaries' rows for its reading; the defined term
    // keeps its own.
    const auto tower = lookup.lookup("東京タワー", 32, 16, on);
    check(same(terms(tower), {"東京タワー/とうきょうタワー*", "東京/とうきょう"}),
          "東京タワー, on: expected [東京タワー/とうきょうタワー*, 東京/とうきょう], got " + join(terms(tower)));
    if (tower.size() == 2) {
      const auto& term = tower[0].term;
      check(tower[0].matched == "東京タワー" && tower[0].deinflected == "東京タワー" && tower[0].trace.empty() &&
                tower[0].preprocessor_steps == 0,
            "東京タワー, on: expected an undeinflected match of the whole text");
      check(term.rules.empty() && term.score == 0, "東京タワー, on: expected no rules and a zero score");
      check(term.frequencies.size() == 1 && term.frequencies[0].dict_name == "meta-frequency" &&
                term.frequencies[0].frequencies.size() == 1 && term.frequencies[0].frequencies[0].value == 5000,
            "東京タワー, on: expected meta-frequency's 5000");
      check(term.pitches.size() == 1 && term.pitches[0].dict_name == "meta-pitch" &&
                term.pitches[0].pitches.size() == 1 && term.pitches[0].pitches[0].position == 5,
            "東京タワー, on: expected meta-pitch's [5]");
      check(tower[1].term.frequencies.size() == 1 && tower[1].term.frequencies[0].frequencies[0].value == 100,
            "東京タワー, on: expected 東京 to keep its own frequency");
    }

    // On: the terms with glossaries keep exactly their order without the
    // option, ties included (the six た terms tie on every key).
    const auto takada_off = find("たかだ", {});
    auto takada_on = find("たかだ", on);
    check(takada_off.size() == 6 && !takada_on.empty() && takada_on.front() == "たかだ/たかだ*",
          "たかだ, on: expected たかだ/たかだ* before the six た terms, got " + join(takada_on));
    if (!takada_on.empty()) takada_on.erase(takada_on.begin());
    check(same(takada_on, takada_off),
          "たかだ: the た terms on " + join(takada_on) + " are not in their order off " + join(takada_off));

    // On: every prefix longer than the defined matches counts, not only the
    // longest one, and a reading-less row reads its own text.
    const auto paon = find("ぴえんぱおん", on);
    check(same(paon, {"ぴえんぱおん/ぴえんぱおん*", "ぴえん/ぴえん*"}),
          "ぴえんぱおん, on: expected [ぴえんぱおん/ぴえんぱおん*, ぴえん/ぴえん*], got " + join(paon));
    // A processed variant is read, keeping its preprocessing step.
    const auto katakana = lookup.lookup("ピエン", 32, 16, on);
    check(same(terms(katakana), {"ぴえん/ぴえん*"}) && katakana[0].matched == "ピエン" &&
              katakana[0].preprocessor_steps > 0,
          "ピエン, on: expected ぴえん* through a preprocessed variant, got " + join(terms(katakana)));

    // On: a row of text that a term with glossaries reads as far is a term too,
    // after that term (hachidori#658). こと is 事's reading and トウキョウ reads
    // as 東京 through its hiragana variant, but no term is written こと or
    // トウキョウ, so their rows without a reading read as their text. 食べた's
    // forms have no rows.
    const std::vector<std::pair<std::string, std::vector<std::string>>> after_cases = {
        {"こと", {"事/こと", "こと/こと*"}},
        {"トウキョウ", {"東京/とうきょう", "トウキョウ/トウキョウ*"}},
        {"食べた", {"食べる/たべる"}}};
    for (const auto& [text, want] : after_cases) {
      const auto got = find(text, on);
      check(same(got, want), text + ", on: expected " + join(want) + ", got " + join(got));
    }

    // On: a reading that no term with glossaries has for its text is a term of
    // its own (hachidori#658). 銃五 is defined without a reading, as JMnedict
    // stores names, so off its rows for じゅうご never show.
    check(same(find("銃五", {}), {"銃五/銃五"}), "銃五, off: expected [銃五/銃五], got " + join(find("銃五", {})));
    const auto jugo = lookup.lookup("銃五", 32, 16, on);
    check(same(terms(jugo), {"銃五/銃五", "銃五/じゅうご*"}),
          "銃五, on: expected [銃五/銃五, 銃五/じゅうご*], got " + join(terms(jugo)));
    if (jugo.size() == 2) {
      check(jugo[0].term.frequencies.empty() && jugo[0].term.pitches.empty(),
            "銃五, on: expected the defined 銃五 to have no rows, since they name じゅうご");
      const auto& term = jugo[1].term;
      check(jugo[1].matched == "銃五" && jugo[1].deinflected == "銃五" && term.frequencies.size() == 1 &&
                term.frequencies[0].dict_name == "meta-frequency" && term.frequencies[0].frequencies.size() == 1 &&
                term.frequencies[0].frequencies[0].value == 12000 && term.pitches.size() == 1 &&
                term.pitches[0].dict_name == "meta-pitch" && term.pitches[0].pitches.size() == 1 &&
                term.pitches[0].pitches[0].position == 1,
            "銃五, on: expected じゅうご with meta-frequency's 12000 and meta-pitch's [1]");
    }
    // Neither a frequency sort nor a cap puts it before a term with glossaries
    // that reads as far; the primary reading still comes first.
    LookupOptions ranked = on;
    ranked.frequency_order = LookupFrequencyOrder::Ascending;
    ranked.frequency_dictionary = "meta-frequency";
    const auto jugo_ranked = find("銃五", ranked);
    check(same(jugo_ranked, {"銃五/銃五", "銃五/じゅうご*"}),
          "銃五, on, ascending: expected [銃五/銃五, 銃五/じゅうご*], got " + join(jugo_ranked));
    const auto jugo_capped = terms(lookup.lookup("銃五", 1, 16, on));
    check(same(jugo_capped, {"銃五/銃五"}), "銃五, on, max_results 1: expected [銃五/銃五], got " + join(jugo_capped));
    LookupOptions primary = on;
    primary.primary_reading = "じゅうご";
    const auto jugo_primary = find("銃五", primary);
    check(same(jugo_primary, {"銃五/じゅうご*", "銃五/銃五"}),
          "銃五, on, primary じゅうご: expected [銃五/じゅうご*, 銃五/銃五], got " + join(jugo_primary));

    // On: a shorter match counts too. Only a row reads 日本 as にっぽん, so on
    // 日本語 it comes after the terms with glossaries that read 日本 and before
    // the shorter 日. It has にっぽん's row and the row without a reading;
    // 日本/にほん keeps its own and that one, which adds no 日本/日本. 日's only
    // row has no reading and 日 is defined, so it is 日/ひ's and adds no 日/日.
    const auto nihongo_off = find("日本語", {});
    check(same(nihongo_off, {"日本語/にほんご", "日本/にほん", "日/ひ"}),
          "日本語, off: expected [日本語/にほんご, 日本/にほん, 日/ひ], got " + join(nihongo_off));
    const auto nihongo = lookup.lookup("日本語", 32, 16, on);
    check(same(terms(nihongo), {"日本語/にほんご", "日本/にほん", "日本/にっぽん*", "日/ひ"}),
          "日本語, on: expected [日本語/にほんご, 日本/にほん, 日本/にっぽん*, 日/ひ], got " + join(terms(nihongo)));
    const auto values = [](const TermResult& term) {
      std::vector<std::string> out;
      for (const auto& entry : term.frequencies) {
        for (const auto& frequency : entry.frequencies) out.push_back(entry.dict_name + ":" + frequency.display_value);
      }
      return out;
    };
    if (nihongo.size() == 4) {
      check(same(values(nihongo[1].term), {"meta-frequency:200", "meta-frequency:300"}),
            "日本/にほん, on: expected its own rows, got " + join(values(nihongo[1].term)));
      check(same(values(nihongo[2].term), {"meta-frequency:4000", "meta-frequency:300"}),
            "日本/にっぽん, on: expected にっぽん's row and the one without a reading, got " +
                join(values(nihongo[2].term)));
      check(same(values(nihongo[3].term), {"meta-frequency:50"}),
            "日/ひ, on: expected the row without a reading, got " + join(values(nihongo[3].term)));
    }
    const auto nihongo_capped = terms(lookup.lookup("日本語", 2, 16, on));
    check(same(nihongo_capped, {"日本語/にほんご", "日本/にほん"}),
          "日本語, on, max_results 2: expected [日本語/にほんご, 日本/にほん], got " + join(nihongo_capped));

    // On: a row has no part of speech, so like a term without one it matches
    // only text that needs no deinflection (ググった is not read as ググる).
    check(find("ググった", on).empty(), "ググった, on: expected no result");
    const auto gugu = find("ググる", on);
    check(same(gugu, {"ググる/ググる*"}), "ググる, on: expected [ググる/ググる*], got " + join(gugu));

    // On: a kanji frequency is not a term.
    check(find("鰯", on).empty(), "鰯, on: expected no result from a kanji_meta_bank row");

    // On: a pitch dictionary's phonetic transcription is a row too.
    const auto jugemu = lookup.lookup("寿限無", 32, 16, on);
    check(same(terms(jugemu), {"寿限無/じゅげむ*"}) && jugemu[0].term.frequencies.empty() &&
              jugemu[0].term.pitches.size() == 1 && jugemu[0].term.pitches[0].transcriptions.size() == 1 &&
              jugemu[0].term.pitches[0].transcriptions[0] == "dʑɯɡemɯ",
          "寿限無, on: expected [寿限無/じゅげむ*] with its IPA, got " + join(terms(jugemu)));

    // On: the readings rows name are each a term, in the order the frequency and
    // then the pitch dictionaries list them; an explicit frequency sort reorders
    // them like any other terms.
    const auto auto_readings = find("重複語", on);
    check(same(auto_readings, {"重複語/ちょうふくご*", "重複語/じゅうふくご*"}),
          "重複語, on, auto: expected [重複語/ちょうふくご*, 重複語/じゅうふくご*], got " + join(auto_readings));
    LookupOptions sorted = on;
    sorted.frequency_order = LookupFrequencyOrder::Ascending;
    sorted.frequency_dictionary = "meta-frequency";
    const auto sorted_readings = find("重複語", sorted);
    check(same(sorted_readings, {"重複語/じゅうふくご*", "重複語/ちょうふくご*"}),
          "重複語, on, ascending: expected [重複語/じゅうふくご*, 重複語/ちょうふくご*], got " + join(sorted_readings));

    // On: the metadata-only terms come first, so a capped list can lose the
    // last defined ones.
    const auto capped = terms(lookup.lookup("東京タワー", 1, 16, on));
    check(same(capped, {"東京タワー/とうきょうタワー*"}),
          "東京タワー, on, max_results 1: expected [東京タワー/とうきょうタワー*], got " + join(capped));

    // On: lookup_dictionary answers one term dictionary only.
    const auto scoped = terms(lookup.lookup_dictionary("東京タワー", defined, 32, 16, on));
    check(same(scoped, {"東京/とうきょう"}), "lookup_dictionary, on: expected [東京/とうきょう], got " + join(scoped));

    // Without glossary text and pitches (LookupOptions::glossary_text and
    // pitches, both on by default): the same results in the same order, with
    // the same matches, frequencies and glossary dictionaries, tags and scores,
    // but no glossary text, no compressed data and no pitches.
    {
      const auto described = [](const std::vector<LookupResult>& results, bool details) {
        std::vector<std::string> out;
        for (const auto& result : results) {
          const auto& term = result.term;
          std::string line = result.matched + "|" + result.deinflected + "|" + term.expression + "/" + term.reading +
                             "|" + term.rules + "|" + std::to_string(term.score) + "|" +
                             std::to_string(result.trace.size()) + "|" + std::to_string(result.preprocessor_steps);
          for (const auto& entry : term.frequencies) {
            line += "|f:" + entry.dict_name;
            for (const auto& value : entry.frequencies) {
              line += ":" + std::to_string(value.value) + "=" + value.display_value;
            }
          }
          for (const auto& glossary : term.glossaries) {
            line += "|g:" + glossary.dict_name + ":" + glossary.definition_tags + ":" + glossary.term_tags + ":" +
                    std::to_string(glossary.score);
            if (details) {
              line += ":" + glossary.glossary;
            } else if (!glossary.glossary.empty() || glossary.compressed_data != nullptr ||
                       glossary.compressed_size != 0 || glossary.zstd_dict != nullptr) {
              line += ":kept";
            }
          }
          if (details) {
            line += "|p:" + std::to_string(term.pitches.size());
          } else if (!term.pitches.empty()) {
            line += "|p:kept";
          }
          out.push_back(line);
        }
        return out;
      };
      // Also with a dictionary selection, as Hachidori's language profiles send
      // one: a lookup reads a selection's frequency and pitch rows apart.
      for (const auto& [metadata, selected] :
           std::vector<std::pair<bool, bool>>{{false, false}, {true, false}, {false, true}, {true, true}}) {
        LookupOptions full;
        if (selected) {
          full.dictionaries = std::vector<std::string>{defined, frequency, pitch};
        }
        full.metadata_only_terms = metadata;
        full.frequency_order = LookupFrequencyOrder::Ascending;
        full.frequency_dictionary = "meta-frequency";
        LookupOptions bare = full;
        bare.glossary_text = false;
        bare.pitches = false;
        for (const std::string text :
             {"東京タワー", "重複語", "銃五", "寿限無", "日本語", "食べた", "ことた", "た", "二義語"}) {
          const auto with = lookup.lookup(text, 32, 16, full);
          const auto without = lookup.lookup(text, 32, 16, bare);
          // The full results do have text and pitches, so a bare result that kept
          // them would differ.
          std::vector<std::string> expected = described(with, false);
          for (auto& line : expected) {
            if (const size_t at = line.find("|p:kept"); at != std::string::npos) {
              line.erase(at, 7);
            }
            for (size_t at; (at = line.find(":kept")) != std::string::npos;) {
              line.erase(at, 5);
            }
          }
          const auto got = described(without, false);
          check(same(got, expected), text + (metadata ? ", metadata on" : "") + (selected ? ", selected" : "") +
                                         ", bare: expected " + join(expected) + ", got " + join(got));
          const bool texts = std::ranges::any_of(with, [](const LookupResult& r) {
            return std::ranges::any_of(r.term.glossaries, [](const GlossaryEntry& g) { return !g.glossary.empty(); });
          });
          check(texts || with.empty() ||
                    std::ranges::all_of(with, [](const LookupResult& r) { return r.term.glossaries.empty(); }),
                text + ": the full lookup decompressed its glossaries");
        }
        const bool pitched = std::ranges::any_of(lookup.lookup("東京タワー", 32, 16, full),
                                                 [](const LookupResult& r) { return !r.term.pitches.empty(); });
        check(!metadata || pitched, "東京タワー, metadata on: the full lookup has the tower's pitch");
        // Without text, a dictionary's glossaries are still sorted by score:
        // 二義語's second row comes first.
        const auto senses = lookup.lookup("二義語", 32, 16, bare);
        check(!senses.empty() && senses[0].term.glossaries.size() == 2 && senses[0].term.glossaries[0].score == 5 &&
                  senses[0].term.glossaries[1].score == 0,
              "二義語, bare: the higher-scored sense first");
      }
    }
  }

  // --- LookupOptions::prefer_written, off by default. --------------------------
  {
    const std::filesystem::path out5 = root / "out5";
    std::filesystem::create_directories(out5);
    const auto dictionary = [&](const std::string& title, const std::string& bank) {
      return import_dict(root, out5, title,
                         {{"index.json", R"({"title":")" + title + R"(","format":3,"revision":"1"})"},
                          {"term_bank_1.json", bank}});
    };
    const std::string words = dictionary("words", R"([["だ","だ","","",500,["to be"],1,""],)"
                                                  R"(["ダナ","ダナ","","",10,["Dana"],2,""],)"
                                                  R"(["凄い","すごい","","adj-i",400,["great"],3,""],)"
                                                  R"(["素","す","","",300,["plain"],4,""],)"
                                                  R"(["かわいい","かわいい","","adj-i",400,["cute"],5,""],)"
                                                  R"(["カワイ","カワイ","","",5,["Kawai"],6,""],)"
                                                  R"(["は","は","","",600,["topic"],7,""],)"
                                                  R"(["ハート","ハート","","",200,["heart"],8,""]])");
    const std::string names = dictionary("names", R"([["ダメナ","ダメナ","","",10,["Damena"],1,""]])");
    DictionaryQuery query;
    check(query.add_term_dict(words), "add words");
    check(query.add_term_dict(names), "add names");
    Lookup lookup(query, deinflector);
    LookupOptions on;
    on.prefer_written = true;
    const auto find = [&](const std::string& text, const LookupOptions& options, int max_results = 16) {
      std::vector<std::string> out;
      for (const auto& r : lookup.lookup(text, max_results, 16, options)) {
        out.push_back(r.matched + ">" + r.term.expression + (r.trace.empty() ? "" : "*"));
      }
      return out;
    };
    const auto expect = [&](const std::string& text, const std::vector<std::string>& want) {
      const auto got = find(text, on);
      check(same(got, want), text + ", prefer_written: expected " + join(want) + ", got " + join(got));
    };
    expect("だな。", {"だ>だ", "だな>ダナ"});
    check(same(find("だな。", on, 1), {"だ>だ"}), "だな。, prefer_written, max_results 1");
    expect("ダナさん", {"ダナ>ダナ", "ダ>だ"});
    expect("カワイイじゃない", {"カワイイ>かわいい", "カワイ>カワイ"});
    // は is no word where ー goes on.
    expect("はーと", {"はーと>ハート", "は>は"});
    expect("スゴーイ！", {"スゴーイ>凄い", "ス>素"});
    expect("ｽﾞ", {});
    expect("す\u3099", {});
    expect("ｽです", {"ｽ>素"});
    // A name from a dictionary ranked above the shorter word's stays first,
    // whatever the two scores; below it, it goes behind.
    expect("だめな", {"だ>だ", "だめな>ダメナ"});
    check(query.set_dict_order({names, words}), "names first");
    expect("だめな", {"だめな>ダメナ", "だ>だ"});
    // Off: the longest match, as Yomitan.
    check(same(find("だな。", {}), {"だな>ダナ", "だ>だ"}), "だな。, off: " + join(find("だな。", {})));
    check(same(find("ｽﾞ", {}), {"ｽ>素"}), "ｽﾞ, off: " + join(find("ｽﾞ", {})));
  }

  std::filesystem::remove_all(root);
  if (failures) {
    std::fprintf(stderr, "%d failure(s)\n", failures);
    return 1;
  }
  std::puts("lookup order: ok");
  return 0;
}
