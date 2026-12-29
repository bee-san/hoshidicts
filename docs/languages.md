<!-- SPDX-License-Identifier: GPL-3.0-or-later -->
# Languages in hoshidicts

Status: approved design (Phase 1, revision 9; reviewed by three independent
reviewers), implemented by the language framework pull request
([bee-san/hoshidicts#45](https://github.com/bee-san/hoshidicts/pull/45)).
This file is the contract for language packs and wins over any prompt, issue
or comment that disagrees with it.

hoshidicts looks words up in Yomitan-format dictionaries. Until now every
lookup ran the Japanese pipeline compiled into `src/deinflector.cpp` and
`src/text_processor/`. This document describes how the engine supports many
languages at once: one generic, data-driven pipeline, and one self-contained
**language pack** per language. Japanese becomes the first pack and must give
exactly the results it gives today.

The host side (Hachidori's per-language profiles, settings, themes, Anki and
audio) is specified in Hachidori's
[`docs/languages.md`](https://github.com/bee-san/hachidori/blob/feat/multi-language/docs/languages.md).
This file covers what lives in this repository: the pack format, the engine
API, the rule format, the tests and the performance budget. The hard choices
are recorded in [`docs/decisions/`](decisions/).

## Contents

1. [Goals and non-goals](#1-goals-and-non-goals)
2. [Concepts](#2-concepts)
3. [Pack layout](#3-pack-layout)
4. [`language.json`](#4-languagejson)
5. [Character classes](#5-character-classes)
6. [Text processors](#6-text-processors)
7. [`transforms.json`: deinflection rules](#7-transformsjson-deinflection-rules)
8. [Porting from Yomitan](#8-porting-from-yomitan)
9. [The lookup pipeline with a language](#9-the-lookup-pipeline-with-a-language)
10. [Engine API](#10-engine-api)
11. [The Japanese pack](#11-the-japanese-pack)
12. [Tests and the conformance check](#12-tests-and-the-conformance-check)
13. [Performance budget](#13-performance-budget)
14. [Adding a language](#14-adding-a-language)
15. [Working on packs in parallel](#15-working-on-packs-in-parallel)
16. [Known limits](#16-known-limits)

## 1. Goals and non-goals

Goals:

- **One engine, many languages at once.** Every lookup and deinflection names
  its language and may name the dictionaries to use. A host can answer a
  Japanese page and an English page from the same loaded engine without
  reloading anything.
- **A language is data.** Adding a language means adding one directory,
  `languages/<code>/`, with no edit to engine code, CMake files, CI workflows
  or any shared list. Packs are discovered by directory.
- **Yomitan's rules port mechanically.** Every rule in Yomitan's
  `ext/js/language/*/*-transforms.js` at
  [d3c54c1](https://github.com/yomidevs/yomitan/tree/d3c54c10264673eca0d66b970ef74cd5c8b048e3/ext/js/language)
  can be written in the pack format (section 8 lists how), the 10,946 literal
  ones are converted by a script, and a differential check compares the
  engine with Yomitan's own transformer.
- **Japanese is unchanged.** The Japanese pack reproduces today's
  deinflections, traces, text-processor variants and lookup results exactly,
  at the same speed (sections 11 and 13).
- **Every pack is tested the same way.** One conformance test validates any
  pack and runs its corpus in CI.

Non-goals:

- Morphological analysers (MeCab-style tokenisers), machine translation,
  language detection from text statistics.
- Localising user-interface text. Rule names and descriptions are shown to
  learners as data; the host's own interface stays English.
- Arbitrary code in packs. A pack can only use the constructs this document
  lists. A language that needs a new algorithm gets a new named builtin in the
  engine through a framework change (section 15).

## 2. Concepts

- **Pack**: everything the engine and its hosts need to know about one
  language, in `languages/<code>/`. A pack has a descriptor
  (`language.json`), optional deinflection rules (`transforms.json`), tests,
  and a README with sources and licences.
- **Registry**: the set of packs a running engine has loaded
  (`LanguageRegistry`). It starts with the built-in Japanese pack; hosts load
  other packs from a directory or from JSON strings.
- **Language code**: the pack's directory name and `code` field. It is
  Yomitan's `iso` value for the language (`en`, `ja`, `grc`, `sga`, `aii`,
  ...); `pt` for Portuguese, which Yomitan describes without transforms.
- **Capability**: a named feature a pack declares, such as a character view
  or ruby readings (section 4.6). Hosts use capabilities to decide which
  settings and popup features apply; the engine does not need them.
- **Dictionary selection**: the ordered list of loaded dictionaries a request
  may use (section 9.7). The engine does not know which language a
  dictionary is for; the host does.

The engine has no notion of a user profile. Profiles are a host concept: a
host maps a profile to a language code and a dictionary selection and passes
both with each request.

## 3. Pack layout

```text
languages/
  _template/              copied to start a new pack; never loaded
  ja/
    language.json         descriptor (required)
    transforms.json       deinflection rules (optional)
    README.md             sources, licences, attribution, provenance, measurements, known gaps (required)
    tests/
      yomitan.tsv         Yomitan's own test cases for the language, converted (optional)
      corpus.tsv          inflected form -> lemma pairs from a licensed source (required with transforms)
      cases.tsv           hand-written tricky cases and negatives (optional)
      defaults.tsv        hand-written cases run with the pack's defaults; its first line is `# options: default` (optional)
      gaps.tsv            known failures: reported, not enforced (optional)
      text.tsv            text-processor expectations (optional)
      lookup.tsv          whole-pipeline cases against tests/dictionary/ (optional)
      dictionary/         a tiny Yomitan dictionary as JSON banks (optional)
    sources/              files that are not loaded: own.json, yomitan.json, measurement reports (optional)
```

Rules for the tree:

- A directory whose name starts with `_` is not a pack.
- The engine reads only `language.json` and the file it names as its
  transforms. Everything else is for tests, tools and people.
- Every file in a pack is UTF-8 without a byte-order mark. JSON is formatted
  with two-space indentation, except that each element of a `rules` array may
  sit on one line, which keeps large rule files reviewable.
- `tests/` and `sources/` hold at most 2,000 rows per TSV and 1 MB in total,
  so a fresh clone stays light. Measurements against full dictionaries are
  recorded in the README, not committed as data. `transforms.json` has no size
  limit; section 7.3's cross-product form keeps generated rule sets small.

## 4. `language.json`

Besides its identity fields, the descriptor has seven blocks. The engine
parses `classes`, `text` and `lookup`, and checks the rest only for shape.
Hosts read every block. Unknown keys are an error, so a typo cannot silently
disable a feature.

An abridged English example (section 4.8 has Arabic and Japanese excerpts):

```json
{
  "schema": 1,
  "code": "en",
  "iso639_3": "eng",
  "name": "English",
  "nativeName": "English",
  "bcp47": "en",
  "scripts": ["Latn"],
  "direction": "ltr",
  "classes": {
    "letter": "[A-Za-z\\u00C0-\\u024F]",
    "word": "[{letter}\\p{M}\\p{Nd}]"
  },
  "text": {
    "pattern": "{letter}",
    "scanStart": "word",
    "segmentation": "spaces",
    "wordCharacters": "{word}",
    "wordInternal": null,
    "sentence": {
      "terminators": [".", "!", "?", "\u2026"],
      "quotePairs": [["\u201C", "\u201D"], ["\"", "\""], ["(", ")"]]
    },
    "highlightBreaks": null,
    "lineJoiner": " "
  },
  "lookup": {
    "searchResolution": "word",
    "preprocessors": [
      {"id": "decapitalize", "name": "Decapitalize text", "variants": [[{"case": "lower"}]]},
      {"id": "capitalizeFirstLetter", "name": "Capitalize first letter", "variants": [[{"case": "upperFirst"}]]}
    ],
    "postprocessors": [],
    "readingNormalizer": null,
    "transforms": "transforms.json",
    "traceSelection": "shortest",
    "formOf": "follow",
    "untaggedTerms": "filter",
    "formOfIgnore": [],
    "formOfNormalizer": null,
    "confirmedOrder": "discovery",
    "ownEntry": "first",
    "functionWords": [],
    "variantPasses": []
  },
  "capabilities": {
    "readings": "none",
    "ruby": null,
    "pitchAccent": false,
    "characterView": null,
    "wordHighlighting": true
  },
  "presentation": {
    "typography": {"fontFamily": null, "wordBreak": null, "lineBreak": null, "joinedScript": false},
    "labels": {},
    "displayTransforms": {}
  },
  "settings": [],
  "host": {
    "ttsLanguage": "en-US",
    "audioLanguage": "en",
    "anki": {"noteTypeFamilies": [], "fieldAliases": {"phonetic-transcriptions": ["IPA"]}, "partOfSpeechLabels": {"v": "Verb", "n": "Noun", "adj": "Adjective", "adv": "Adverb"}},
    "frequencySamples": null,
    "recommendedDictionaries": [
      {"name": "Kaikki English-English (kaikki-to-yomitan)", "url": "https://github.com/yomidevs/kaikki-to-yomitan", "description": "Wiktionary-based English definitions with inflection forms.", "licence": "CC BY-SA 4.0"}
    ],
    "sample": {
      "warmup": "running",
      "practice": {"text": "She was running late, so she took the earlier train.", "lookup": "running"},
      "entry": {"expression": "run", "reading": "run", "glossary": ["to move swiftly on foot"], "definitionTags": "v", "matched": "running", "trace": ["-ing"]},
      "character": null
    }
  }
}
```

### 4.1 Identity

| Field | Type | Meaning |
| --- | --- | --- |
| `schema` | `1` | Descriptor schema version. |
| `code` | string | Equals the directory name. Lowercase ASCII letters, 2-3 characters. |
| `iso639_3` | string | ISO 639-3 code (Yomitan's `iso639_3`). |
| `name` | string | English name, shown in English user interfaces. |
| `nativeName` | string | The language's own name for itself. |
| `bcp47` | string | The tag hosts put in `lang` attributes for text in this language, for example `ja`, `zh-Hans`, `ar`. |
| `scripts` | array of ISO 15924 codes | Scripts the language is written in: `Jpan` (ja), `Latn` (en, es), `Arab` (ar), `Kore` (ko), `Hans` and `Hant` (zh). Hosts use it to decide how to label untagged Han text (Hachidori section 10.3); there, `Hani` matches every code that includes Han (`Hani`, `Hans`, `Hant`, `Hanb`, `Jpan`, `Kore`). |
| `direction` | `"ltr"` or `"rtl"` | Direction of running text in this language. |

### 4.2 `classes`

Named character classes (section 5). Other fields refer to them as
`{name}`. A pack may define as many as it needs; there are no global names.

### 4.3 `text`

How text in this language looks on a page. The engine uses
`wordCharacters` and `wordInternal` (section 9.2); hosts use all of it.

| Field | Type | Meaning |
| --- | --- | --- |
| `pattern` | class | Code points that are text in this language. Hosts use it for the "only scan text in this language" gate, debug-log redaction, and to find the runs of text to split into words (section 9.8). |
| `scanStart` | `"cursor"` or `"word"` | Where a host starts a scan. `cursor`: at the hovered character, as Hachidori does for Japanese. `word`: at the start of the hovered word (Yomitan's `scanning.scanResolution: 'word'`). Section 14 recommends a value per language. |
| `segmentation` | `"scan"` or `"spaces"` | How running text divides into words, for word highlighting and line joining. `scan`: words are not separated by spaces (Japanese, Chinese). `spaces`: spaces and punctuation separate words (English, Arabic, Korean). |
| `wordCharacters` | class | The characters a word is made of, for `scanStart: "word"`, `searchResolution: "word"` and `spaces` segmentation. Every other character separates words. |
| `wordInternal` | class or null | Characters that are part of a word's spelling between two word characters and where a lookup never splits a word, such as the Ukrainian apostrophe (м’ясо) or the Catalan middle dot (col·lecció). Hyphens and the English and French apostrophes are not: they separate words, so *minute* in *five-minute*, *mother* in *mother’s* and *homme* in *l’homme* can be looked up. |
| `sentence.terminators` | array of strings | Characters that end a sentence. |
| `sentence.quotePairs` | array of `[open, close]` | Brackets and quotes that a sentence keeps whole. |
| `highlightBreaks` | object or null | `{"sentenceEnd": [...], "clauseEnd": [...]}`: where a host may cut running text into chunks for word highlighting. Null means `sentence.terminators` and no clause breaks. Japanese lists today's Hachidori tables. |
| `lineJoiner` | string | What replaces a line break when a host joins lines of one sentence (subtitles, OCR): `""` for Japanese, `" "` for space-delimited languages. |

### 4.4 `lookup`

The engine-facing block.

| Field | Type | Meaning |
| --- | --- | --- |
| `searchResolution` | `"character"` or `"word"` | Which prefixes of the scanned text are looked up (section 9.2). This is Yomitan's `translation.searchResolution` (`letter` or `word`); `text.scanStart` is Yomitan's `scanning.scanResolution`. |
| `preprocessors` | array of processors | Text variants tried before deinflection (section 6). |
| `postprocessors` | array of processors | Variants of each deinflected form tried before the dictionary query (section 6). Korean needs them: rules run on jamo, dictionaries are written in syllables. |
| `readingNormalizer` | array of steps or null | Applied to readings when the engine groups results (section 9.6). Chinese pinyin uses it. |
| `transforms` | string or null | File name of the deinflection rules in this directory. |
| `traceSelection` | `"shortest"` or `"first"` | When several deinflections reach one term at the same matched length, which trace the result keeps (section 9.6). `shortest` is Yomitan's choice and the default. Japanese uses `first`, today's behaviour. |
| `formOf` | `"follow"` or `"asTerm"` | How a lookup reads a term bank row's form-of references, the `[term, [rules]]` definitions of wiktionary-to-yomitan (kaikki) dictionaries (section 9.10). `follow` is Yomitan's behaviour and the default: the referenced term is looked up, with the rules as trace steps, a row that is only references never appears, and a term the dictionary names ranks first on ties (9.6). `asTerm` reads such a row as an ordinary term, as hoshidicts did before. The template and every new pack say `follow`; Japanese says `asTerm` (section 11). |
| `untaggedTerms` | `"filter"` or `"pass"` | How the part-of-speech filter (section 9.4) treats a dictionary row whose `rules` name no tag. `filter` is Yomitan's behaviour and the default: such a row matches only a form without conditions. `pass`: such a row carries D, every condition with `isDictionaryForm: true` and its `subConditions`, so it matches every form whose conditions overlap D; a form with only intermediate conditions (no dictionary form, such as Spanish `imp`) still does not match it. Tagged rows are filtered as before, and form-of rows (9.10) follow the same test. Choose `pass` when the recommended dictionaries leave `rules` empty on the rows the pack's rules should reach: on every row (wty-pt-en, wty-ru-en, wty-it-en) or on whole parts of speech the rules produce (wty-el-en's nouns and adjectives). Keep `filter` when the dictionary tags those parts of speech and leaves only other rows empty, such as names, phrases, affixes and some form-of rows (wty-en-en, wty-es-en): there `pass` adds false candidates and ranks no more lemmas first. Confirm the choice with `eval-language` on both values (section 14 step 5). The template says `filter`; the Japanese pack has no such field and filters, as before. |
| `functionWords` | array of strings | Words a host's segmenter may split around (section 9.8; Japanese particles today). |
| `variantPasses` | array | Opt-in extra passes, each `{"id", "builtin", "optional": true}`, that a request enables by id. Japanese declares `nekoSpeech` (section 11.4). |

Four more fields refine how a `follow` pack reads references. A pack with
`formOf: "asTerm"` follows none, so it keeps each at its default and the
conformance test refuses any other value.

| Field | Type | Meaning |
| --- | --- | --- |
| `formOfIgnore` | array of strings | Reference rule names (section 9.10). A row any of whose form-of references carries one of these rules contributes no reference: none of its references is followed, and a row that has no other definition is no term, like any row of only references. Rows without such a reference are read as before. Empty by default. For Korean, `eumhun`: kty-ko-en writes a hanja's meaning-and-sound label as a headword whose references carry it (`줄 수` → `[["수", ["eumhun"]], ["수", ["hanja form"]]]`), so *줄 수 있어* showed 수 over two words before the verb 주다. For Vietnamese, `classifier`: wty-vi-en's classifier rows point from a classifier to every noun it counts (`cái` → 924 nouns), which made *cái bàn* about three times slower. |
| `formOfNormalizer` | array of steps or null | Steps for a reference whose text no row of the selection has (section 9.10): the text is looked up once more after them. The step kinds of `readingNormalizer` without `builtin` and `alternatives`. Null by default. Serbo-Croatian needs one: wty-sh-en names lemmas with their accent marks (`davati` → *dȁti*), while its headwords have none (*dati*). |
| `confirmedOrder` | `"discovery"` or `"references"` | How two dictionary-confirmed terms (section 9.6) that tie on every other key are ordered. `discovery`, the default: the term the lookup found first, so a term a rule reaches comes before one only a reference reaches. `references`: the term whose confirming reference comes first in the matched text's own rows, in bank order, then discovery. With wty-la-en, 46 of 59 frequent Latin forms show their lemma first with `references` and 41 with `discovery` (9.6). |
| `ownEntry` | `"first"` or `"afterReferences"` | Where the matched text's own entry ranks against the terms its own form-of rows name (section 9.6). `first`, the default: before them, on its empty trace. `afterReferences`: after them, when the matched text has both. It helps with wty-sh-en, where *bilo* showed "pulse" before *biti*, and hurts with wty-yi-en, whose articles' rows name each other (9.6). |

### 4.5 Readings and pronunciations

Yomitan term banks have a `reading` column. The engine keeps it as written
and, as today, writes the expression into it when a bank leaves it empty, so
a reading that "does not exist" arrives equal to the expression. The pack's
`capabilities.readings` tells hosts what the column means for this language:

- `"required"`: every word has a phonetic reading distinct from its spelling
  (Japanese kana). Hosts require it in user-written entries.
- `"optional"`: dictionaries often give one (Chinese pinyin, Korean hanja
  readings).
- `"none"`: the column is normally empty or a copy of the expression
  (English, Arabic). Hosts do not ask for it.

Pronunciations in IPA arrive as Yomitan `ipa` term metadata and are returned
for every language as they are today, in `PitchEntry::transcriptions`.

### 4.6 `capabilities`

Capabilities describe what a language has, not what a host shows. Each one
has one meaning in every pack.

| Capability | Values | Meaning |
| --- | --- | --- |
| `readings` | `"required"`, `"optional"`, `"none"` | Section 4.5. |
| `ruby` | null or `{"alignment": "kana" \| "syllable" \| "word"}` | Readings are drawn as ruby over the spelling. `kana`: Japanese furigana, anchored on the kana in the spelling. `syllable`: one reading syllable per character, separated by spaces or listed per character (Korean hanja, Chinese with spaced pinyin). `word`: one ruby over the whole word. |
| `pitchAccent` | boolean | Japanese mora pitch accent: downstep positions and H/L patterns from Yomitan `pitch` metadata. Only Japanese sets it. Tone and stress are not pitch accent (section 16). |
| `characterView` | null or object | Single characters can be looked up in character dictionaries (Yomitan `kanji_bank`). See below. |
| `wordHighlighting` | boolean | Hosts can split running text in this language into words (section 9.8). |

`characterView` has these fields:

```json
{
  "name": "Kanji",
  "pattern": "[\\u3400-\\u4DBF\\u4E00-\\u9FFF\\uF900-\\uFAFF\\u{20000}-\\u{2FA1F}]",
  "readingLabels": {"onyomi": "On", "kunyomi": "Kun"},
  "readingSeparator": "\u3001",
  "optional": false
}
```

`pattern` decides which characters of a headword are clickable.
`readingLabels` names the two reading columns of a `kanji_bank` row, which
Yomitan calls `onyomi` and `kunyomi` whatever the language; a Korean pack
could use `{"onyomi": "Eum", "kunyomi": "Hun"}`, a Chinese one
`{"onyomi": "Pinyin", "kunyomi": "Other readings"}`. `readingSeparator` joins
several readings in a host's character view.

Any capability object may set `"optional": true`. An optional capability is
off unless a pack setting with a `capability` effect turns it on (section
4.7), for example a Korean hanja view that only some learners want.

### 4.7 `presentation` and `settings`

`presentation` holds data hosts use to draw text in this language:

- `typography.fontFamily`: a CSS font-family list for text in this language,
  or null to leave fonts to the host's theme.
- `typography.wordBreak` and `typography.lineBreak`: CSS `word-break` and
  `line-break` values for text in this language (`keep-all` for Korean), or
  null to leave them to the host.
- `typography.joinedScript`: true for scripts whose letters join (Arabic,
  Syriac); hosts then never letter-space text in this language, because
  spacing breaks the joins.
- `labels`: host display labels for this language, not linguistic facts:
  `reading` (the name of the reading, default `Reading`), `traceMarker`
  (written before a rule name in compact deinflection trails; default empty,
  Japanese `～`), `readingBrackets` (around a reading shown inline; default
  `["(", ")"]`, Japanese `["《", "》"]`), `senseSeparator` (between plain
  glosses of one sense; default `"; "`) and `listSeparator` (between items in
  running text; default `", "`, Japanese `"、"`).
- `displayTransforms`: named step lists (section 6.2) a host applies to text
  it displays, never to what it looks up, mines or stores.

`settings` declares settings that exist only for this language. Each one has a
type, a default, a label and exactly one effect from a closed list:

```json
{
  "id": "vowelMarks",
  "type": "enum",
  "default": "show",
  "values": [{"id": "show", "label": "Show"}, {"id": "hide", "label": "Hide"}],
  "label": "Vowel marks in headwords",
  "description": "Arabic dictionaries often write short vowels. Hiding them shows words as they appear in most text.",
  "group": "display",
  "effect": {"display": {"fields": ["expression", "reading"], "when": "hide", "transform": "stripVowelMarks"}}
}
```

| Effect | Allowed on | Meaning | Who applies it |
| --- | --- | --- | --- |
| `{"preprocessor": "<id>"}` | boolean | Turns an optional preprocessor (declared with `"optional": true`) on while the setting is true. | Engine, through the request's `languageOptions`. |
| `{"transforms": ["<id>", ...]}` | boolean | Turns optional transforms (declared with `"optional": true` in `transforms.json`) on. | Engine. |
| `{"variantPass": "<id>"}` | boolean | Enables a declared variant pass. | Engine. |
| `{"display": {"fields": [...], "when": <value>, "transform": "<name>"}}` | any type | Applies a display transform to the named result fields (`expression`, `reading`) while the setting has the given value. | Host renderer. |
| `{"capability": "<name>"}` | boolean | Turns an optional capability on (section 4.6). | Host. |

Types are `boolean`, `enum` (`values` list) and `number` (`min`, `max`,
`step`). `group` is `lookup` (shown with scanning settings) or `display`
(shown with popup appearance). Hosts render these settings without
language-specific code, store their values per profile, keep values whose id
they do not know (a pack may have renamed a setting), and fall back to
`default` for a missing or invalid value. Hachidori's document describes the
user-facing side.

### 4.8 `host`

Data a reading host needs, kept with the language so that one pull request
describes a language completely. The engine checks only its shape.

| Field | Meaning |
| --- | --- |
| `ttsLanguage` | BCP 47 tag for speech synthesis (`ja-JP`, `en-US`, `ar-SA`). |
| `audioLanguage` | The value of `{language}` in audio-source URL templates. Yomitan passes ISO 639-1 codes. |
| `anki.noteTypeFamilies` | Note-type families a host can detect and map automatically. Hachidori knows `kiku`, `lapis` and `senren`; only Japanese lists them. |
| `anki.fieldAliases` | Extra Anki field names that suggest a marker, for example `{"phonetic-transcriptions": ["IPA"]}`. Keys are the host's Anki marker names (Hachidori's `{phonetic-transcriptions}`, `{reading}`, …); a key that names no marker suggests nothing. |
| `anki.partOfSpeechLabels` | Readable names for the part-of-speech tags this language's dictionaries use. |
| `frequencySamples` | `{"common": [10 words], "rare": [10 words]}` a host uses to tell whether a frequency dictionary lists ranks or counts, or null. |
| `recommendedDictionaries` | Links to dictionaries for the language: `name`, `url` (a download or release page), `description`, `licence`. Hosts link to them; they are not installed automatically. |
| `sample.warmup` | A word looked up once after loading to warm the engine. |
| `sample.practice` | A short sentence for a first-run exercise and the word it invites the user to look up. |
| `sample.entry` | A fake dictionary entry for settings previews; hosts add their own scaffolding (frequencies, tags, images) around it. Its `reading` follows the engine: equal to `expression` when the language has no readings. |
| `sample.character` | A fake character entry, or null without a character view. |

Arabic excerpt:

```json
{
  "code": "ar", "bcp47": "ar", "direction": "rtl", "scripts": ["Arab"],
  "classes": {
    "letter": "[\\u0620-\\u065F\\u066E-\\u06D3\\u06D5\\u06EE\\u06EF\\u06FA-\\u06FC\\u06FF]",
    "harakat": "[\\u0618-\\u061A\\u064B-\\u0656\\u0670]"
  },
  "text": {"pattern": "[{letter}{harakat}\\u0640]", "scanStart": "word", "segmentation": "spaces",
           "wordCharacters": "[{letter}{harakat}\\u0640]", "wordInternal": null,
           "sentence": {"terminators": [".", "!", "\u061F", "\u2026"], "quotePairs": [["\u00AB", "\u00BB"], ["(", ")"]]},
           "highlightBreaks": null, "lineJoiner": " "},
  "lookup": {"searchResolution": "word", "preprocessors": [
    {"id": "removeArabicScriptDiacritics", "name": "Remove diacritics", "variants": [[{"strip": "{harakat}"}]]},
    {"id": "removeTatweel", "name": "Remove tatweel", "variants": [[{"strip": "[\\u0640]"}]]},
    {"id": "normalizeUnicode", "name": "Normalize Unicode", "variants": [[{"normalize": "NFKC"}]]},
    {"id": "addHamzaTop", "name": "Add hamza on top", "variants": [[{"map": {"\u0627": "\u0623"}, "at": "first"}]]}
  ]},
  "presentation": {"typography": {"fontFamily": null, "wordBreak": null, "lineBreak": null, "joinedScript": true},
                   "displayTransforms": {"stripVowelMarks": [{"strip": "{harakat}"}]}}
}
```

Japanese excerpt (section 11 has the rest):

```json
{
  "code": "ja", "bcp47": "ja", "direction": "ltr", "scripts": ["Jpan"],
  "text": {"pattern": "[\\u3005-\\u3007\\u303B\\u3040-\\u30FF\\u31F0-\\u31FF\\u3400-\\u4DBF\\u4E00-\\u9FFF\\uF900-\\uFAFF\\uFF66-\\uFF9F\\u{20000}-\\u{2FA1F}]",
           "scanStart": "cursor", "segmentation": "scan", "lineJoiner": "",
           "highlightBreaks": {"sentenceEnd": ["\u3002", "\uFF0E", "\uFF01", "\uFF1F", "!", "?", "\u2026", "\u2025"],
                               "clauseEnd": ["\u3001", "\uFF0C", ",", " ", "\u3000"]}},
  "lookup": {"searchResolution": "character", "traceSelection": "first", "preprocessors": [
    {"id": "nfkc", "variants": [[{"builtin": "ja.nfkc"}]]},
    {"id": "kana", "variants": [[{"builtin": "ja.katakanaToHiragana"}], [{"builtin": "ja.hiraganaToKatakana"}]]}
  ]},
  "capabilities": {"readings": "required", "ruby": {"alignment": "kana"}, "pitchAccent": true,
                   "characterView": {"name": "Kanji", "pattern": "[\\u3400-\\u4DBF\\u4E00-\\u9FFF\\uF900-\\uFAFF\\u{20000}-\\u{2FA1F}]",
                                     "readingLabels": {"onyomi": "On", "kunyomi": "Kun"}, "readingSeparator": "\u3001"},
                   "wordHighlighting": true}
}
```

## 5. Character classes

A field that holds a class contains either one bracket expression or one bare
reference `{name}`. The syntax is accepted both by the engine's own parser
and, once references are expanded, by JavaScript's `RegExp` with the `u`
flag:

- one bracket expression: `[...]`, optionally negated with `[^...]`;
- literal characters (escape `\`, `]`, `^` and `-` with a backslash);
- `\uXXXX` and `\u{X...}` code point escapes, and ranges `a-z`,
  `\u4E00-\u9FFF`;
- Unicode general categories: `\p{L}`, `\p{Lu}`, `\p{Ll}`, `\p{M}`,
  `\p{Mn}`, `\p{N}`, `\p{Nd}`, `\p{P}`, `\p{S}`, `\p{Z}` and the other
  two-letter categories, answered from utf8proc in the engine;
- `{name}` inside a bracket expression stands for another class's members;
  references may not form cycles.

The JavaScript expansion of references is `tools/lib/classes.mjs`, which
`tools/check-classes.mjs` uses and hosts import to expand the patterns they
copy (Hachidori's `sync-languages.mjs`).

Exact rules both implementations follow: an unescaped `^` other than the
negation, an unescaped `-` that is not between two characters, and any `}`
outside a reference are errors (write `\^`, `\-`, `\u007D`); a `{` always
starts a reference; the only escapes are `\\`, `\]`, `\^`, `\-`, `\uXXXX`,
`\u{X…}` (1-6 hex digits) and `\p{…}`; surrogate escapes `\uD800`-`\uDFFF`
and `\P{…}` are rejected (negate with `[^…]`); `\p{…}` takes the 7
one-letter and 30 two-letter general categories, not `LC`; class names match
`[A-Za-z_][A-Za-z0-9_]*`; a range needs characters at both ends, in order;
`[]` and `[^]` are accepted. A reference to a negated class inside a bracket
expression is allowed; the JavaScript expansion lists its members as ranges.

Script properties (`\p{Script=Latin}`, `\p{scx=Han}`) are not accepted: the
engine has no script table. Write the ranges instead. The conformance test
checks that every class parses in both implementations and that both accept
the same code points over all of Unicode (utf8proc 2.11 and Node 22 both
implement Unicode 17.0 and agree on every general category; the check catches
drift when either moves).

## 6. Text processors

### 6.1 Processors

A processor turns one text into a few variants. The engine applies the pack's
processors in order, each to every variant the previous ones produced, as
`text_processor::process` does for Japanese today:

1. Start with `[(input, steps = 0)]`.
2. For each processor, for each current variant, for each of the processor's
   `variants`: apply its steps; if the output differs from the variant, keep
   it with `steps + 1`. Unless the processor sets `"keepInput": false`, also
   keep the variant itself with its own steps. With `"keepInput": false`, an
   output equal to its input is kept with its own steps, so a text the
   processor does not change (Yiddish without diacritics, text without Hangul)
   is still looked up. A text seen twice keeps its smallest `steps`.
3. After each processor, sort the variants by code points.
4. Stop adding variants for one input after 4,096; the conformance test fails
   a pack whose corpus reaches that limit.

`steps` counts the processors that changed the text. The lookup order
prefers fewer steps (section 9.6), so a word found as written beats one found
through normalisation.

```json
{"id": "kana", "name": "Convert hiragana and katakana",
 "variants": [[{"builtin": "ja.katakanaToHiragana"}], [{"builtin": "ja.hiraganaToKatakana"}]]}
```

`"keepInput": false` means the processor replaces each variant rather than
adding to it, as Yomitan's Korean `disassembleHangul` and Yiddish
`removeYiddishDiacritics` do. `"optional": true` makes the processor off
unless a request turns it on through a pack setting (section 4.7).

### 6.2 Steps

A variant is a list of steps applied in order. The step kinds are a closed
list; anything else needs a builtin.

| Step | Example | Meaning |
| --- | --- | --- |
| `case` | `{"case": "lower"}` | `lower`, `upper`, `upperFirst` (first code point) or `lowerFirst`, with the results JavaScript's `toLowerCase` and `toUpperCase` give: full case mappings including Final_Sigma (ΟΔΟΣ → οδος), U+0130 (İ → i + U+0307) and expansions (ß → SS). The engine adds these SpecialCasing entries to utf8proc's simple mappings. |
| `normalize` | `{"normalize": "NFD"}`, `{"normalize": "NFKD", "within": "[\\u3300-\\u33FF]"}` | Unicode normalisation `NFC`, `NFD`, `NFKC` or `NFKD`, of the whole text or only of the runs of code points in `within`. |
| `strip` | `{"strip": "[\\u0300-\\u036F]"}` | Removes every code point in the class. |
| `map` | `{"map": {"\u00E6": "ae", "\u0153": "oe"}, "at": "all"}` | Literal replacement, longest key first, scanning left to right. `at` is `all` (default), `first`, `last` (the last of the left-to-right non-overlapping matches: `aaa` with key `aa` changes the first two letters), `start` (the text must begin with the key) or `end`. |
| `pattern` | `{"pattern": "(l\|dell\|all)['\u2019]", "replace": "", "global": true}` (abridged; Italian's real list has 12 words) | A regular expression replacement in the dialect of section 7.6. With `"repeat": true` it is applied again until the text stops changing, at most 16 times. |
| `alternatives` | `{"alternatives": {"dj": ["\u0111"], "c": ["\u010D", "\u0107"]}, "limit": 4096}` | Produces every combination of the listed alternatives, up to `limit` variants. At each match the key itself is the first choice and the listed alternatives follow in order (c → c, č, ć). As in Yomitan's generator, the first match varies slowest, and the limit keeps the first `limit` variants in that order. Keys may be several characters; at each position the longest key wins. The text is NFC-normalised first. Only allowed as the only step of its variant. |
| `builtin` | `{"builtin": "hangul.disassemble"}` | A named routine compiled into the engine (section 6.3). |

Greek's `removeDoubleAcuteAccents`, which keeps only the first acute accent,
is written as `[{"normalize": "NFD"}, {"pattern": "(\u0301[^\u0301]*)\u0301",
"replace": "$1", "repeat": true}, {"normalize": "NFC"}]`.

`readingNormalizer`, a rule's `then` steps and
`presentation.displayTransforms` are step lists with the same kinds, except
that display transforms and `then` steps may not use `builtin` or
`alternatives`. Hosts implement `case`, `normalize`, `strip`, `map` and
`pattern` for display transforms.

A text a step writes, a `map` value, an alternative or a `pattern`
replacement, is at most 64 code points, and an `alternatives` step's `limit`
at most 4,096; packs past either do not load.
And the engine stops a step list once its text has more than 16 × (n + 32)
code points, n being the code points of the text it was given (for
processors, the text `process_text` was given; for a rule's `then` list,
the search's input), with a repeated `pattern` checked after every round. A
processor whose list goes past that adds nothing for the text, as if the
list had not changed it (with `"keepInput": false` the text is kept), a
`readingNormalizer` or `formOfNormalizer` leaves its text as it was, and a
rule's output is dropped (section 7.4). So a pattern that doubles the text,
repeated 16 times, stops after the round that passes the limit instead of
writing 65,536 copies; a `normalize` step expands one code point to at most
18 (NFKD of U+FDFA), well within it. `tests/classes.json` records a step
applied alone, without the limit (section 12.1).

### 6.3 Builtins

Builtins are the only code a pack can name. Each is small, deterministic and
tested in the engine.

| Builtin | Used by | What it does |
| --- | --- | --- |
| `ja.nfkc` | ja | NFKC normalisation as `nfkc` does today. |
| `ja.katakanaToHiragana`, `ja.hiraganaToKatakana` | ja | Today's kana conversions, including the prolonged sound mark. |
| `ja.collapseEmphatic`, `ja.collapseEmphaticFull` | ja | `collapse_emphatic_sequences` with and without the full collapse. |
| `ja.fullwidthAlphanumeric` | ja | `alphanumeric_to_fullwidth`. |
| `ja.standardizeKanji` | ja | The kanji-processor variant table (`kanji_variants.cpp`). |
| `ja.expandIterationMarks`, `ja.kanjiNumbers`, `ja.stripMiddleDots` | ja | Today's three hoshidicts-only processors. |
| `ja.stretchedAdjective` | ja (optional) | Katakana that ends in ーイ as hiragana that keeps its ー (スゴーイ → すごーい), for `LookupOptions::prefer_written`. |
| `ja.nekoSpeech` | ja (variant pass) | NekoPara cat speech (section 11.4). |
| `hangul.disassemble`, `hangul.assemble` | ko | Hangul syllables to jamo and back, matching [hangul-js](https://github.com/e-/Hangul.js) as Yomitan's Korean rules expect, including compound jamo. |
| `vi.toneMarksOld`, `vi.toneMarksNew` | vi | Yomitan's `normalizeDiacritics`: moves the tone mark to the old-style or new-style vowel. Its regular expressions use lookbehind and case-insensitive matching, which the dialect excludes, so it is code. |

A new builtin is a framework change: it needs an issue, a pull request to
`src/languages/builtins/` with tests, and an entry in this table.

## 7. `transforms.json`: deinflection rules

### 7.1 Shape

The file is Yomitan's `LanguageTransformDescriptor` written as JSON:

```json
{
  "schema": 1,
  "conditions": {
    "v": {"name": "Verb", "isDictionaryForm": true, "subConditions": ["v_phr"]},
    "v_phr": {"name": "Phrasal verb", "isDictionaryForm": true},
    "n": {"name": "Noun", "isDictionaryForm": true, "subConditions": ["np", "ns"]},
    "np": {"name": "Noun plural", "isDictionaryForm": true},
    "ns": {"name": "Noun singular", "isDictionaryForm": true}
  },
  "wordLists": {
    "particles": ["about", "away", "back", "down", "off", "on", "out", "over", "up"]
  },
  "transforms": [
    {
      "id": "plural",
      "name": "plural",
      "description": "Plural form of a noun",
      "source": "yomitan",
      "rules": [
        {"type": "suffix", "inflected": "s", "deinflected": "", "conditionsIn": ["np"], "conditionsOut": ["ns"]},
        {"type": "suffix", "inflected": "ies", "deinflected": "y", "conditionsIn": ["np"], "conditionsOut": ["ns"], "source": "both"}
      ]
    }
  ]
}
```

- `conditions` keeps Yomitan's fields: `name`, `isDictionaryForm`,
  `subConditions`, and optional `i18n` (kept, unused). The engine allocates
  one bit per condition without `subConditions`, in file order; a condition
  with `subConditions` stands for the union of their bits. At most 32 bits.
- `wordLists` names lists of words that `phrasal` and `interposedObject`
  rules refer to.
- `transforms` is an array, so the order of transforms is explicit. Order
  decides the order of results and, with `traceSelection: "first"`, which
  trace a result shows (section 9.6).
- `id` is unique in the file; corpora name transforms by id (section 12.2).
  `name` is the short trace label hosts show (`past`, `-た`).
  `description` is the longer explanation.
- `source` records provenance: `own` (written for this pack), `yomitan`
  (ported from Yomitan) or `both` (written independently and also in
  Yomitan). A rule inherits its transform's `source` unless it sets its own.
- `optional: true` on a transform keeps it off unless a request enables it
  (section 4.7).
- Any rule may have `then`: a list of text steps (section 6.2) applied to that
  rule's output only. Modern Greek uses it to strip accents after removing the
  prefix ξανα-.

### 7.2 Conditions

Conditions mean what they mean in Yomitan:

- A rule applies to a text whose current conditions are 0 or overlap the
  rule's `conditionsIn`. Conditions are 0 for the scanned text itself and for
  the output of a rule with an empty `conditionsOut`; a rule with an empty
  `conditionsIn` therefore applies only to those.
- The rule's output carries `conditionsOut`.
- A dictionary term matches a deinflected form when the form's conditions
  are 0 or overlap the conditions of the term's `rules` tags. A tag counts
  when a condition of that name has `isDictionaryForm: true`; tags the pack
  does not know are ignored, as Yomitan ignores them. A term without tags
  matches only conditions 0, unless the pack's `lookup.untaggedTerms` is
  `pass` (sections 4.4 and 9.4).

### 7.3 Rule types

Every rule has `type`, `conditionsIn` and `conditionsOut`. The engine indexes
rules by their literal parts, so lookups never scan the whole rule list.

| Type | Fields | Applies when | Produces |
| --- | --- | --- | --- |
| `suffix` | `inflected`, `deinflected`, stem constraints, `stemChange` | the text ends with `inflected` (which may be empty only with a stem constraint) | the text with that ending replaced by `deinflected` |
| `prefix` | `inflected`, `deinflected`, stem constraints | the text starts with `inflected` | the text with that beginning replaced |
| `wholeWord` | `inflected`, `deinflected` | the text equals `inflected` | `deinflected` |
| `circumfix` | `inflectedPrefix`, `deinflectedPrefix`, `inflectedSuffix`, `deinflectedSuffix`, stem constraints, `stemChange`; or the cross-product form below | the text starts and ends with the two parts, which do not overlap | both parts replaced |
| `replace` | `inflected`, `deinflected`, `occurrence` (`all`, `first`, `last`), `notAtStart` | the text contains `inflected` | each chosen occurrence replaced |
| `phrasal` | `inflected`, `deinflected`, `followedBy` (a word list) | the text has at least two words, the first ends with `inflected`, and the second is in the list | the first word's ending replaced; every other word kept (*looked up to* → *look up to*) |
| `interposedObject` | `particles` (a word list), `guardWords` (a word list), optional `verbGuardWords` (a word list) | the text is a verb that is not in `verbGuardWords`, then one or more space-separated runs of any characters other than a space, none of whose pieces (the parts between non-word characters) is in `guardWords`, then a word in `particles` | the runs between the verb and the particle removed (*put it on*, *put Mary’s coat on*, *put the long-sleeved shirt on* → *put on*) |
| `pattern` | `pattern`, `replacement`, `anchorSuffix` or `anchorPrefix` | the text ends (or starts) with the anchor and matches `pattern` | `pattern` replaced by `replacement` |

In `phrasal` rules, and for the verb and the particle of `interposedObject`,
words are runs of the pack's `text.wordCharacters` separated by single spaces.
A word matches a list entry exactly, and
both keep every word after the particle (*put it on the table* → *put on the
table*). Yomitan matches a particle as a prefix of the next word (*looked
uptown* → *look uptown*); the pack does not, and lists that as a Yomitan defect
(section 8.2).

`verbGuardWords` keeps `interposedObject` from reading an auxiliary as the
verb: the rule does not apply when its first word is in the list. The verb is
one word, so it is compared whole, as `guardWords` compares a piece's parts.
It is the first word of the text the rule receives, after the preprocessors
and any earlier rule: English's past rule `had ` → `have ` turns *had
pointed out* into *have pointed out*, whose verb is still listed, while its
3rd-person rule turns *was a night out* into *wa a night out*, whose verb is
not listed, so the rule gives *wa out*.
`guardWords` cannot stop these readings, because the word after an auxiliary
is usually a participle, an open class (*had pointed out*, *had picked up*),
and such a reading matches more of the text than the word itself, so it comes
first (section 9.6). English lists its auxiliaries:

```json
"wordLists": {
  "auxiliaries": ["am", "is", "are", "was", "were", "be", "been", "being", "have", "has", "had", "having", "do", "does", "did", "done", "doing"]
}
```

```json
{"type": "interposedObject", "particles": "particles", "guardWords": "objectGuards", "verbGuardWords": "auxiliaries",
 "conditionsIn": [], "conditionsOut": ["v"]}
```

With the list, *had pointed out* and *have turned out* do not give *have out*,
while *pointed it out* still gives *point out*. The readings it loses are those
whose verb is an auxiliary, such as *had it out* and *did his coat up*.
Without `verbGuardWords` the first word may be any word.

Stem constraints apply to the stem: the text that remains between the matched
parts.

| Constraint | Meaning |
| --- | --- |
| `stemMinLength` | The stem has at least this many code points (default 0). |
| `stemCharacters` | Every stem code point is in this class. |
| `stemContains` | At least one stem code point is in this class. |
| `stemStartsWith`, `stemEndsWith` | The stem's first (last) code point is in this class. |
| `stemNotStartsWith`, `stemNotEndsWith` | The stem's first (last) code point is not in this class, or the stem is empty. |
| `stemStartsWithText`, `stemNotStartsWithText` | The stem does (does not) begin with this literal string; Spanish *jue* and *hue* use it. |

`stemChange` changes the stem while the affix is replaced:

```json
{"type": "suffix", "inflected": "o", "deinflected": "ar", "conditionsIn": ["v_ar"], "conditionsOut": ["v_ar"],
 "stemChange": {"from": ["ie"], "to": "e", "occurrence": "first"}}
```

`from` lists strings to look for in the stem, at most 64 of at most 64 code
points each; `occurrence` picks the `first`
or `last` match of any of them that satisfies `between`, and at one position
the longest `from` wins. Optional `between` is a class that every code point
between the change and the end of the stem must belong to, with
`betweenMinLength` (default 1) of them (Ukrainian `[ое]` → `і` before final
consonants, Tagalog u → o). The rule does not apply when the stem has no
such match.

**Cross-product form.** A `circumfix` may give `prefixes` and `suffixes`
instead of the four single fields: `{"type": "circumfix", "prefixes": [["و",
""], ["ف", ""]], "suffixes": [["ه", ""], ["ها", ""]], ...}` stands for every
combination, expanded when the pack loads. Arabic's generated rules fit in a
few dozen such rows instead of 6,570.

Affixes, and the texts a rule writes in their place (`deinflected`,
`deinflectedPrefix`, `deinflectedSuffix`, the deinflected half of a
cross-product pair, `stemChange.to` and a pattern's `replacement`), are at
most 64 code points; packs with longer ones do not load (section 7.4).

### 7.4 Recursion and cycles

Deinflection is the depth-first search hoshidicts uses today:

1. Record the text with its conditions and trace as a result.
2. Find the matching rules, in this order: suffix-indexed rules (`suffix`,
   `wholeWord`, `circumfix` by its suffix, `pattern` with `anchorSuffix`)
   through a trie of reversed suffixes, longest matched suffix first; then
   prefix-indexed rules (`prefix`, `pattern` with `anchorPrefix`) through a
   trie of prefixes, longest first; then `phrasal` rules through a trie of
   first-word endings, longest first; then `interposedObject` and `replace`
   rules in file order. Rules that match at one node apply in file order.
3. Expand every output the same way, with the rule's `conditionsOut`, before
   the next rule applies to its input (depth first), within the bounds below.

For Japanese, which has only suffix and whole-word rules, this is today's
order exactly (section 11). An output equal to one already produced by the
same rule from the same text earlier in the same trace is skipped, as
Yomitan's `isCycle` skips it, but the engine checks only outputs that are
not shorter than their input (section 7.5), where Yomitan checks every one.
A cycle that passes through a shortening rule is therefore cut one step
later than in Yomitan: with `b` → "" and `a` → `ab`, the text `ab` gives
`ab`, `a`, `ab` and `a` again, with a longer trace, where Yomitan stops after
the second `ab`. The repeated result has the text and conditions of an
earlier one, so the sets the differential check compares and the results of
a lookup are the same. No Yomitan language at d3c54c1, Japanese included,
reaches a cycle on its test sources, their prefixes or inputs built from its
affixes. An output that is the empty text is neither recorded nor expanded,
as today (れば → "" from "れば"); an empty text is never a headword. Yomitan
records such outputs, so the differential check drops them on Yomitan's
side.

**Bounds.** The cycle check does not stop rules that keep making new texts.
With `e` → `is` and `is` → `ae`, neither with conditions, *Rome* gives
*Romis*, *Romae*, *Romais*, *Romaae*, … for ever, growing a code point every
second step. The search before these bounds recursed until the stack
overflowed; Yomitan's `LanguageTransformer.transform` (d3c54c1), a loop over
a growing list, never returns. These bounds make every search, every rule
application and every processor end in bounded time and memory, whatever a
pack says, with one exception: the matching of a single regular expression.
A `pattern` rule or step is matched by the platform's `std::wregex`, which
libc++ (Hachidori's WebAssembly build, Apple and Android) stops after 4,096
steps per code unit of the text, the rule or step then not applying, and
libstdc++ (GCC builds, such as `hoshidicts-cli` and CI) does not stop at all.
So a pack must not use ambiguous repetition such as `(?:a+)+` (section 7.6).
The text a search starts from (a processed variant of the scanned text, or a
variant pass's reading) is its input:

| Bound | Value | What happens |
| --- | ---: | --- |
| growth | 32 code points | an output more than 32 code points longer than the input is neither recorded nor expanded |
| depth | 128 rules | an output that would be the 129th rule of its chain is neither recorded nor expanded |
| results | 65,536 | the search stops once it holds 65,536 deinflections, the input included |
| work | 1,048,576 units | the search stops when its work budget is spent; a lookup's searches and processors share one budget |

The work budget counts what a search and a lookup do:

- a unit for every rule application a search tries (every rule whose
  conditions and options let it apply to a text), whether it gives an output
  or not;
- a unit for every 256 bytes the application writes: its output, and each
  step of its `then` list, a code point counting 4 bytes;
- a unit for every code point a regular expression reads: a `pattern` rule,
  and each round of a `pattern` step (the steps the matcher takes on them are
  not counted; see above);
- a unit for every 64 operations that grow with a text or with a pack: a
  rule its conditions or options skip, a code point a trie walk reads, a step
  of the cycle check, a byte the stem constraints and `replace`, `phrasal`
  and `interposedObject` rules read, a `stemChange` string tried at a stem
  position, a `map` or `alternatives` key tried, and for each optional
  processor a processor list visits, on or off, the look-up of its id in the
  request's options (about log2 of the options it enables, which a lookup
  sorts once);
- for each builtin or step list a pre- or postprocessor applies, a unit, with
  its writes, reads and operations counted as above;
- for each variant a pre- or postprocessor keeps, a unit, and a unit for every
  256 bytes of it (a code point counting 4), for the hashing, copying and
  sorting that keep it;
- for each text a variant pass reads, and each reading it makes, the same: a
  unit, and a unit for every 256 bytes;
- a unit for every text a lookup looks up in its dictionaries: each
  deinflection, or each of its postprocessed forms, and each variant by which
  it recognises long keys (section 9.1).

A search given no budget has one of its own. A lookup gives one budget to
everything it does: every prefix it scans and its processed variants, every
search of them, every variant pass reading and its search, every
postprocessed form. Once the budget is spent, each later search records its
input and nothing more, processors stop, the variants made so far being the
result, variant passes make no more readings, and the texts left are still
looked up, so the text as written always is. `Deinflector::deinflect_neko_speech`,
a corpus row (section 12.2) and `hoshidicts-cli deinflect` share one budget
across a text's processors and searches in the same way. The budget is per
lookup: a host that makes many lookups for one request, as Hachidori's
segmenter makes one for each code point of its text, multiplies it, and
should limit such requests itself.

Load-time limits keep each unit small. The texts a rule writes are at most
64 code points (7.3), as are those of steps (6.2), so a rule's output before
its `then` list is at most 64 times its input; a `stemChange` has at most 64
`from` strings of at most 64 code points; an `alternatives` step makes at
most 4,096 texts. A step list stops once its text has more than 16 × (n + 32)
code points, n being the code points of the search's input: in a rule's
`then` list the text so far is the output, which the growth bound drops (a
`then` step that writes 8 copies of each code point, with `repeat`, stops at
its third round on a 2-code-point input). Processors use the same limit
(section 6.2). A trie node's children are found by binary search, however
many it has.

Growth and depth end every chain; the results bound also ends a search whose
rules fan out, which 2 rules can make exponential (each replacing the first
`a` with `b` or with `c` gives 2^17 − 1 texts from 16 `a`s, all of one
length); the work budget ends a search whose rules each apply to every text
(with 2,000 rules that append to a text, the search of `a` spends it holding
315 deinflections), and a lookup whose processors make many variants of each
prefix, or whose postprocessors make thousands of forms of each
deinflection. Only an output a bound drops, and what the work after a spent
budget would have found, is lost; everything recorded before stays, in the
same order. Memory is bounded with the work. Before the budget is spent,
every deinflection a lookup holds costs at least two units (its try, or the
reading or variant it is, and its look-up), and a unit pays for at most 256
bytes of text; once it is spent, each prefix the lookup still scans adds its
text and nothing more. The most memory a lookup took in these tests and the
audits' adversarial packs is 163 MB natively, in 0.71 s: processors that
make 4,096 variants of 768 code points from 16, read by the `ja.nekoSpeech`
pass (about 87,000 readings of 1.8 KB when the budget is spent). A pack whose
two rules both append to every text, on 16 code points of 4 bytes each
(349,606 deinflections of up to 192 bytes), with a postprocessor that makes
up to 4,096 forms of each, takes 130 MB, in 0.52 s, and 97 MB, in 0.22 s,
without the postprocessor.

The values come from two censuses. The first measured the unbounded search
on main 5ca9a6f, for the 15 packs on main and the 11 in open pull requests:
each pack's corpus strings and their prefixes, `host.sample` texts and their
windows of 1 to 16 code points, inputs built from its affixes, 20,000
generated strings (rule endings chained onto stems), and for Japanese the
206,148 inputs of `ja-deinflect-parity`, each with every option on and with
the defaults:

| | Deepest chain | Longest output | Largest search |
| --- | ---: | ---: | ---: |
| Japanese, the parity inputs | 44 rules (食べ + させ × 40 + られなかった) | +1 | 212 |
| any pack, corpus, prefixes, samples, affix inputs | 10 rules (Tagalog) | +17 (Serbo-Croatian *i* → *i/languages M to Z*) | 2,694 (Ancient Greek) |
| any pack, generated strings | 15 rules (Tagalog) | +13 (English placeholders) | 6,058 (Ancient Greek) |

The second measured the work of whole lookups with these bounds
(`lookup_search`, which counts all of the above), for the 26 packs on main
6d89fda and in open pull requests: a lookup of every corpus string, one at
every cursor position of the `host.sample` texts, of every input built from
the affixes, of 5,000 generated strings and, for Japanese, of the parity
inputs, with every option on and with the defaults, at scan lengths 16 and
32 (1,202,416 lookups each):

| | Scan 16 | Scan 32 |
| --- | ---: | ---: |
| Japanese, the parity inputs | 12,750 units | 12,750 units |
| any pack, corpus strings and samples | 87,105 (Arabic) | 87,105 (Arabic) |
| any pack, every input | 313,194 (Arabic, a generated string) | 488,534 (Arabic, a generated string) |

The depth bound is about 3 times the parity test's deepest chain and 8 times
the deepest from other inputs; the margin is about twice the longest output;
the results bound about 10 times the largest search; the work budget about
12 times the busiest lookup of real text and 2.1 times the busiest of all.
None is reached by any input of either census, so every result above is the
same with the bounds, and `ja-deinflect-parity` checks that none is reached
on its inputs, their processed variants and their cat-speech readings, nor by
the lookups of its sources, deep chains and generated strings. A pack that
reaches one fails the conformance test (section 12.1 step 7), and
`hoshidicts-cli deinflect` and `eval-language` say so on standard error
(section 10.3).

The search keeps its own stack of the texts it is expanding, so a chain of
128 rules takes no more native or WebAssembly stack than a chain of one; the
recursion it replaced took about 2 KiB of native stack per rule.

The trace of a result lists the transforms applied, in application order, as
`{id, name, description}`. Yomitan lists them newest first; converters and
tests reverse it.

### 7.5 Speed

The engine keeps the matches of one trie walk (at most 64 per trie, the
affix limit) on the search's own stack, which each thread reuses from one
search to the next, allocates nothing per rule application except the
output string (a buffer of its own, so that a long output a bound drops is
never carried into a later result), and runs the cycle check only for rules
whose output is not shorter than their input. The growth bound counts the
input's code points only once an output is longer than a quarter of the
input's bytes plus the margin, and an output's only when it is longer than
the limit in bytes. Repeated outputs are not deduplicated during the search,
and each one is looked up (section 9.5).

### 7.6 The `pattern` dialect

`pattern` rules and steps use a small regular-expression grammar that the
conformance test parses. Within it, C++ `std::wregex` (ECMAScript grammar,
classic locale) and JavaScript give the same results:

- Allowed: literals, `.`, bracket classes with `\uXXXX` escapes and ranges,
  `{name}` class references (expanded before compiling), groups `(...)`,
  non-capturing `(?:...)`, alternation `|`, quantifiers `? * + {m,n}` and
  their lazy forms, anchors `^ $`, lookahead `(?=...)` and `(?!...)`,
  back-references `\1`-`\9`, and `$1`-`$9` and `$&` in replacements. The only
  flag is `global`.
- Rejected: lookbehind, `\p{...}`, `\u{...}`, named groups, the shorthand
  classes `\s \S \w \W \b \B \d \D` (their meaning differs between the two
  implementations), POSIX brackets such as `[[:alpha:]]`, and any other flag.
  Write the characters as a class, both cases included.
- Rejected because std::regex and JavaScript read them differently (each one
  found by a random test of dialect patterns against libstdc++ 14, Emscripten
  6.0.9's libc++ and Node 22):
  - a `global` pattern that can match the empty text (`a*?`, `x*`, `a?|b`,
    `$`): after an empty match std::regex tries a non-empty match at the same
    place and JavaScript moves one unit on, so `a*?` with `-` on `baaa` gives
    `-b-------` in the engine and `-b-a-a-a-` in JavaScript;
  - a back-reference to a group that may not take part in the match because
    it is in another alternative (`(a)|b\1`) or repeated at least zero times
    (`(a)?\1`, `(a)*\1`): JavaScript matches the empty text there and
    std::regex fails;
  - a capturing group inside a repeated group (`(?:(x)|y)*z`, `((a)|b)*`):
    JavaScript clears it on every repetition and std::regex keeps the last
    value, so `[$1]` on `xyz` gives `[]` and `[x]`;
  - a quantifier on a group, or on a back-reference to a group, that can
    match the empty text (`(a*)*`, `(?:a|())*`, `(?:a?)+`): std::regex takes
    exponential time on them; libstdc++ ran one such pattern for over 120 s
    on six characters, and libc++ gives up with `error_complexity`, so the
    step or rule silently does nothing;
  - `^` inside a lookahead (`[ab]+(?!^)`): libstdc++ runs a lookahead as a
    search of its own and takes its start for the start of the text;
  - a capturing group inside a lookahead (`(?=(a))ac|ab`, `(?!(a)b)a|ab`):
    libstdc++ copies the captures of a lookahead into the match and keeps
    them when the match then fails on that path, so `(?=(a))ac|ab` with
    `[$1]` on `ab` gives `[a]` in the engine and `[]` in JavaScript and
    libc++. Write `(?:...)` inside a lookahead. This rule also refuses a
    back-reference to a group in a negative lookahead (`(?!(a))\1`), where
    JavaScript matches the empty text and std::regex fails;
  - a back-reference inside a lookahead (`(a)(?=\1)`): libc++ compiles a
    lookahead as a regex of its own and numbers its groups from 1, so a
    back-reference there names the lookahead's own group, or none:
    `(a)(?=\1)` does not compile, and `(a)(?=(b)\1)` matches `abb` where
    JavaScript and libstdc++ match `aba`. libc++ is the C++ library of
    Hachidori's WebAssembly build and of Apple platforms, and CI builds with
    libstdc++, so a pack with such a pattern would pass CI and then fail to
    load, or use the wrong group, there.

  A group can match the empty text when one of its alternatives can: an
  alternative can when every one of its terms can, and anchors, lookaheads,
  terms with a quantifier whose minimum is 0, and groups and back-references
  to groups that can match the empty text can. The checks are the same in
  `tools/lib/classes.mjs` and the engine. A pattern can still take
  exponential time in both implementations, as `(a+)+b` does in JavaScript;
  write each repeated part so that only one way of repeating it can match a
  given text. Such a pattern also differs in libc++: it
  gives up a match attempt after 4,096 steps per code unit of the remaining
  text and throws `error_complexity`, and the engine then treats the text as
  not matching, so the step or rule does nothing where JavaScript and
  libstdc++ replace. Overlapping alternatives under a quantifier cause this
  as much as nested quantifiers: `(?:a|aa)+b|c` with `Z` on 18 `a`s and a
  `c` gives the 18 `a`s and `Z` in JavaScript and libstdc++ and the text
  unchanged in libc++, and `(?:a+)+b|c` differs from 13 `a`s on. A pattern
  can see a text much longer than the scan length (16 code points by
  default): a processor's steps may make up to 16 × (n + 32) code points of
  n, and a rule's output may be 32 code points longer than its input (7.4),
  so 16 `a`s behind a `map` of `a` to `aaaa` reach a rule's pattern as 64.
  The work budget does not count a match's steps (7.4), so write each
  repeated part so that only one way of repeating it can match a given
  text.
- Exact rules: quantifiers `{m}`, `{m,}` and `{m,n}` with m ≤ n ≤ 65535; a
  back-reference `\N` only after group N has closed and never followed by a
  digit; outside classes the escapes `\` + one of `^$\.*+?()[]{}|/` and
  `\uXXXX`; inside classes `\\ \] \^ \- \[` and `\uXXXX`, with an
  unescaped `[` rejected (std::regex reads `[:`, `[.`, `[=` as POSIX
  brackets) and `[]`/`[^]` rejected; no quantifier on `^`, `$` or a
  lookahead; no quantifier directly after a literal above U+FFFF (it would
  repeat half a surrogate pair); in replacements only `$1`-`$9` (at most the
  number of groups, not followed by a digit) and `$&`, so `$$` is rejected.
- The engine converts text to UTF-16 and gives `std::wregex` one code unit
  per `wchar_t`, so `.` and negated classes match one UTF-16 unit on every
  platform, as in JavaScript without the `u` flag. Classes in a pattern may
  therefore contain only code points up to U+FFFF. A `{name}` reference
  expands to explicit ranges computed from the same Unicode tables on both
  sides (general categories included); referencing a class with members above
  U+FFFF is an error.
- A `pattern` rule names an anchor literal that every text it matches ends
  with (`anchorSuffix`) or starts with (`anchorPrefix`). The engine tries the
  pattern only on texts with that anchor.
- Each pattern costs heap when it is compiled (about 11 KB for a pattern with
  a 78-word alternation in WebAssembly) and time when it is tried (2.5-9.5 µs
  per `regex_search` in WebAssembly). Section 13 gives the budget.

Use `pattern` only when no other type fits. Section 8 shows the Yomitan rules
that need it: German separated prefixes, the Spanish pronominal rule, Tagalog
reduplication and the Ukrainian fleeting vowel.

`std::wregex` adds 60,106 bytes (2.1%) to Hachidori's single-thread
WebAssembly bundle, measured by building it with and without a function that
compiles, searches and replaces.

## 8. Porting from Yomitan

### 8.1 The port tool

`tools/port-yomitan-transforms.mjs <yomitan checkout> <code>` imports
`ext/js/language/<code>/*-transforms.js` with Node and writes
`languages/<code>/sources/yomitan.json`. It never reads a rule's `type` or
`deinflected` fields, which do not always describe the rule (194 rules in
Yomitan have a misleading `type`, and Yiddish's 60 umlaut rules carry
`deinflected: ''` while their function changes the stem). It classifies each
rule by the shape of its `isInflected` source and by calling its `deinflect`
on probe stems from several scripts (Latin, Cyrillic, Greek, Arabic, Hebrew,
precomposed Hangul, kana, with combining sequences), resetting `lastIndex`
before every call because 28 rules carry the `g` flag:

| Source shape | Check | Pack rule |
| --- | --- | --- |
| `L$` preceded by nothing, by `n` dots or by `.{n}`, `L` free of metacharacters | `deinflect(s + L) == s + D` for every probe stem `s` of at least `n` code points | `suffix` with `inflected: L`, `deinflected: D`, `stemMinLength: n` |
| `^L` | `deinflect(L + s) == D + s` for every probe stem | `prefix` |
| `^L$` | `deinflect` returns one constant | `wholeWord` |
| anything else, or an empty affix | | `{"type": "todo", "isInflected": "<source>", "conditionsIn": [...], "conditionsOut": [...]}` |

`conditions`, transform keys (as `id`), names, descriptions and `i18n` are
copied, and transform key order becomes array order. The conformance test
rejects a pack with a `todo`, so every non-literal rule gets mapped by hand.

`tools/port-yomitan-tests.mjs <yomitan checkout> <code>` converts Yomitan's
`test/language/<name>-transforms.test.js` into `tests/yomitan.tsv`, with
transform ids as reasons, as `tests/generate_deinflection_fixture.mjs` does
for Japanese today.

### 8.2 The differential check

Yomitan's own tests are small or missing for most languages (about 382 cases
for Arabic's 7,157 rules, 14 for Tagalog's 635, none for French, Basque,
Georgian or Old Irish). So `tools/check-yomitan.mjs`, run in CI, compares the
engine with Yomitan's own `LanguageTransformer` for every pack that has
`source: "yomitan"` rules. It generates inputs from each Yomitan rule's
affixes on stems from the pack's letter class, adds Yomitan's test sources and
every prefix of them, runs Yomitan's transformer at d3c54c1 and
`hoshidicts-cli deinflect --transforms <code>/sources/yomitan.json` on each,
and requires the same set of (text, conditions). The CLI checks the pack with
its own `lookup.transforms` file and then deinflects with the rules of
`sources/yomitan.json` alone, every optional transform of that file on and
none of the pack's own (section 10.3), so a pack setting that turns on one of
the pack's own optional transforms neither stops nor changes the comparison.
Yomitan defects the pack does
not reproduce are listed with a reason in `sources/yomitan-differences.tsv`
(columns `kind id side input text conditions reason`: `kind` is `rule` or
`processor`; `id` a transform id in the result's trace or a Yomitan processor
id, or `*`; `side` is `yomitan`, `pack` or `*`; `input`, `text` and
`conditions` are exact, `*` or `/regex/` (u flag), conditions as names in
declaration order joined by `|`; `reason` is required; an unpaired Yomitan
processor is `processor <id> yomitan * * *`),
for example Korean's `suffixInflection('', '다', [], ['ida'])`, which turns
every text into 다 because `slice(0, -0)` is empty, Yiddish rules that return
`''`, and English particles matched as word prefixes. Inputs for rules without
literal affixes come from the mapped pack rule (circumfix parts,
`stemChange.from`, pattern anchors, word lists) and from the pack's corpus
words. The check resets `lastIndex` before every call to a rule with the `g`
flag, so Yomitan's output does not depend on the order of the inputs.

The same tool compares processors. For each Yomitan pre- and postprocessor of
the language it takes the pack processor with the same `id` and runs both on
the corpus sources, the `host.sample` texts and inputs built from the
characters the processor names, and requires the same set of outputs,
including whether the input is kept. Korean's builtins are compared with
Yomitan's processors through Yomitan's hangul-js bundle, Vietnamese's
directly. A plain checkout has no `ext/lib/`, and `tools/lib/yomitan.mjs`
replaces a missing bundle with a stub that throws when a processor uses it,
so CI first builds `ext/lib/hangul-js.js` into its own Yomitan checkout with
`tools/yomitan-libs/`. Its lockfile pins exactly esbuild 0.25.1, its 25
platform packages and hangul-js 0.2.6, as Yomitan's lockfile at d3c54c1 has
them in every field; Yomitan's records hangul-js by version only, so its URL
and hash are pinned in `build.mjs` (the registry's, which Yomitan's lockfile
had until 96f81f1). `build.mjs --lockfile-only` checks this before `npm ci`
reads the lockfile. `build.mjs` then bundles Yomitan's `dev/lib/hangul-js.js`
with the options of Yomitan's `dev/build-libs.js`, and writes the result only
when it has the sha256 of the file Yomitan's own build writes. It refuses any
directory that is not the top of a git work tree at d3c54c1, and writes only
inside it. A local run builds the bundle in a copy of the checkout, never in
a shared one. `--ignore-scripts=false` runs esbuild's install script, which
checks the platform binary's version (the build itself does not need it);
`--include=optional` installs the platform package even where npm's
configuration omits optional packages, so the script never fetches one
outside the lockfile:

```sh
cp -a /path/to/yomitan /tmp/yomitan-built
node tools/yomitan-libs/build.mjs --lockfile-only /tmp/yomitan-built
npm ci --prefix tools/yomitan-libs --ignore-scripts=false --include=optional
node tools/yomitan-libs/build.mjs /tmp/yomitan-built
node tools/check-yomitan.mjs /tmp/yomitan-built --all --cli build/hoshidicts-cli
YOMITAN_DIR=/tmp/yomitan-built node --test tools/test/
```

The last command also compares the Korean pack in
`tools/test/fixtures/korean/` with Yomitan's processors through the bundle.

A Yomitan processor that no pack processor pairs with by id fails the check
unless `sources/yomitan-differences.tsv` lists it; that file lists every
deliberate difference. The Japanese pack is exempt: its processors are proved
against today's code (section 11.3). Ports that look plausible can differ:
Yiddish `combineYiddishLigatures` replaces the first occurrence of each
ligature in list order, which takes seven `map` steps with `at: "first"`, not
one `map` with `at: "all"`.

### 8.3 Constructs that are not literal

From a census of every Yomitan file at d3c54c1 (18,361 rules: 10,946 literal,
7,415 not):

| Language | Yomitan construct | Count | Pack rule |
| --- | --- | ---: | --- |
| ar | `sandwichInflection`: prefix + Arabic-letter stem + suffix, generated by `getImperfectRules` | 6,570 | `circumfix` in cross-product form, `stemCharacters` Yomitan's `arabicLetters` class (which includes U+064B-U+065F), `stemMinLength: 1` |
| ar | `(?<!ن)` / `(?<!ت)` before an affix (`conditionalSuffixInflection`, `conditionalPrefixInflection`) | 50 | `suffix` with `stemNotEndsWith`, `prefix` with `stemNotStartsWith` |
| de | `^ge([letters]+)t$` → `$1n`, `$1en` | 2 | `circumfix` |
| de | `^(ab\|an\|…)ge([letters]+)t$` | 2 | `circumfix` in cross-product form over the 66 prefixes |
| de | separated prefix `^([letters]+) .+ ab$` → `$1 ab` | 66 | `pattern` with `anchorSuffix: " ab"` |
| el | `^ξανα` removed, then accents stripped | 1 | `prefix` with `then: [{"normalize": "NFD"}, {"strip": "[\\u0300-\\u036F]"}, {"normalize": "NFC"}]` |
| en | phrasal verbs `^\w*ed (?:about\|…)` (from `createPhrasalVerbInflection`) | 38 | `phrasal`, one per suffix rule, `followedBy` the 78-word list |
| en | interposed object | 1 | `interposedObject` with Yomitan's particle and preposition lists |
| es | stem changes `ie→e`, `ue→o`, `i→e`, `u→o` with endings | 26 | `suffix` with `stemChange` |
| es | of those 26, three -ar rules: `ue→u` when the text starts with `jue` (*jugar*), otherwise `ue→o` | 3 of the 26 | a `suffix` with `stemChange` ue → u and `stemStartsWithText: "jue"`, beside the `ue→o` rule with `stemNotStartsWithText: "jue"` |
| es | of those 26, three -er rules: `hue→o` when the text starts with `hue` (*huele* → *oler*), otherwise `ue→o` | 3 of the 26 | a `suffix` with `stemChange` hue → o and `stemStartsWithText: "hue"`, beside the `ue→o` rule with `stemNotStartsWithText: "hue"` |
| es | reflexive `(me\|te\|se\|nos\|os) (\w+)(ar\|er\|ir)` → `$2$3se` | 1 | `pattern` with `anchorPrefix` per pronoun |
| ko | `suffixInflection('', '다', [], ['ida'])` | 1 | not ported (a Yomitan defect; section 8.2) |
| sga | global replacement, optionally not at the start (`tryAlternateOrthography`) | 27 | `replace` with `occurrence: "all"` and `notAtStart` |
| sq | `.*[^j]E$` | 6 | `suffix` with `stemNotEndsWith: "[j]"`, `stemMinLength: 1` |
| tl | `sandwichInflection` (`^P\w+S$`) | 420 | `circumfix`, `stemMinLength: 1` |
| tl | the same with u → o | 60 | `circumfix` with `stemChange` and `between` |
| tl | u → o before consonants at a suffix | 4 | `suffix` with `stemChange` and `between` |
| tl | reduplication `^(P)(C*V)(\2)` | 15 | `pattern` with `anchorPrefix` and a back-reference |
| tl | hyphen removal | 1 | `replace` |
| uk | `[ое]([C]+)E$` → `і$1D` | 29 | `suffix` with `stemChange` and `between` |
| uk | fleeting vowel `([C])([C])E$` → `$1е$2D` and `$1о$2D`, where D is ь for nine endings and empty for и, у, а and ом (`fleetingVowelInflection`, 13 endings × 2 vowels) | 26 | one `pattern` per ending and vowel, anchored on that ending |
| uk | `.[ое]Xі$` | 6 | `suffix` with `stemChange` |
| uk | zero ending after a closed syllable `[V].*[C]$` → text + ending | 3 | `suffix` with empty `inflected`, `stemContains` the vowels and `stemEndsWith` the consonants |
| uk | minimum stems (`requireStem`) | 333 | literal `suffix` with `stemMinLength` |
| yi | umlaut mutation of the stem's last vowel letter | 60 | `suffix` with `stemChange` (`occurrence: "last"`, `between`) |

Every pre- and postprocessor in Yomitan is a step kind of section 6.2, except
Hangul jamo and Vietnamese tone placement (builtins) and Japanese romaji input
(not offered). Georgian's transforms declare `language: 'kat'` although its
descriptor is `ka`, so Yomitan never applies them; the `ka` pack uses them as
written.

## 9. The lookup pipeline with a language

A request names a language. Everything else is as today unless this section
says otherwise.

### 9.1 Scan

The host passes text that starts where the pack's `scanStart` says and a
`scan_length` in code points. The long-key extension for keys longer than 16
code points (`scan.idx`) works for every language: the engine computes the
variants of the first eight code points explicitly, whatever the resolution,
when the scan covers at least eight code points (a shorter scan never extends,
as today), through the pack's pre- and postprocessors without deinflection, so
they are written as dictionaries write keys (for Korean, in syllables again).

### 9.2 Prefixes

`character` resolution looks up every prefix from `scan_length` code points
down to one, as today. `word` resolution looks up only prefixes that end at a
word boundary: the end of the text, or a position after a word character
(`text.wordCharacters`, with `wordInternal` characters counting as word
characters between two of them) followed by a character that is not one.
*reading a book* gives *reading a book*, *reading a* and *reading*, never
*rea*. When `scan_length` ends inside a word, the window grows to that word's
end (up to the text the host passed), so a word longer than the scan length
(*desafortunadamente*, 18 code points) is still looked up. Packs with
character resolution, such as German, reach long keys through the long-key
index instead.

### 9.3 Processing and deinflection

Each prefix goes through the pack's preprocessors (section 6.1), each variant
through the pack's deinflector (section 7), and each deinflected form through
the pack's postprocessors, whose changes add to the variant's `steps` as
preprocessors' do. Enabled variant passes run where they run today for
Japanese (section 11.4).

### 9.4 Query and part-of-speech filter

Each form is looked up in the selected dictionaries. A term is kept when the
form's conditions are 0 or overlap the conditions of the term's `rules` tags
under this pack's conditions (section 7.2). `LookupOptions::pos_filter_exempt`
lists dictionaries whose terms skip the filter, for dictionaries without
`rules` such as MDX imports; it is empty by default, which is today's
behaviour.

**Terms without tags.** A row is untagged when its `rules` column is empty
(or only whitespace); a row with any tag, even one the pack does not know,
is tagged. wiktionary-to-yomitan writes `rules` only for the languages that
have Yomitan transforms: wty-pt-en, wty-ru-en and wty-it-en leave it empty
on every row, and wty-el-en tags only verbs (142,141 of its 294,619 rows).
With `lookup.untaggedTerms: "filter"` (the default, as Yomitan's
`conditionsMatch`), an untagged row carries no conditions, so it matches
only a form with conditions 0: the text as written and the output of rules
with an empty `conditionsOut`. With `"pass"`, an untagged row carries D, the
union of the bits of every condition with `isDictionaryForm: true`, with
their `subConditions`. It matches every form whose conditions are 0 or
overlap D, and not a form whose conditions are all intermediate (conditions
that are no dictionary form, such as Spanish `imp` or Portuguese `vf`, a verb
form whose enclitic pronoun was removed). So `casa-se`, which the rules read as `casa`
with `vf` and then as `casar` with `v`, finds the verb *casar* and not the
noun *casa* in a dictionary that tags neither. Tagged rows are filtered as
with `"filter"`. A term's rows count together, as above, including rows of
other selected dictionaries: a term with a tagged and an untagged row passes
when either does, so under `"pass"` one dictionary without tags (an MDX
import has none) lets every term it shares with a tagged dictionary through.
A pack with no `isDictionaryForm: true` condition, or without transforms, has
D = 0, and with `"pass"` it looks up exactly as with `"filter"`. The check is
one flag per row the filter already reads: the Japanese benchmark of section
13, which filters, gave the same p50 and p95 before and after it, within the
noise of repeated runs.

A pack chooses `"pass"` when its recommended dictionaries leave `rules`
empty on the rows its rules should reach: on every row, or on whole parts of
speech that its rules produce. Its rules then keep the conditions section 14
asks for, which still stop chains of rules (7.2) and still filter tagged
dictionaries. Under `"filter"` such a dictionary makes the rules useless:
with wty-ru-en, which tags no row, a Russian pack's whole-word lookups of
1,420 UniMorph forms gave exactly the results of the same pack with every
rule removed (1,347 lemmas first), and with `"pass"` 1,353 found their lemma
first. The other way out, an empty `conditionsOut` on every rule that yields
a dictionary form, lets every such output be deinflected again by every rule.
For the 500 most frequent words of FrequencyWords el_50k, a Greek rule set
of 852 rules gives 5.1 deinflections per word with its noun and adjective
conditions, and 2,031 with those outputs emptied (885,526 for *ανησυχείς*).

A pack keeps `"filter"` when its dictionaries tag the parts of speech its
rules produce and leave only other rows empty. wty-en-en leaves 15.7% of its
rows untagged: names, phrases, interjections, affixes and some form-of rows.
wty-es-en leaves 1.4%: names, adverbs, phrases, affixes and some form-of
rows. Under `"pass"` those rows carry D, so verb and noun rules reach them. With the en and es packs and those dictionaries,
`"pass"` ranked the same number of lemmas first on six of eight test files
and one fewer on two (en `corpus.tsv` 942 → 941 of 1,594, es `gaps.tsv`
8 → 7 of 35). It raised the false candidates on seven files, by 12% to 115%.

Measure both values with `eval-language` and the recommended dictionary
(section 14 step 5); it reads the field as a lookup does. `"pass"` also lets
through untagged words of other parts of speech (a noun for a verb rule),
which `firstRank` and the false candidates show. The terms only frequency
and pitch dictionaries have (`LookupOptions::metadata_only_terms`) are not
affected: their rows answer only forms with conditions 0, whatever the pack
says.

### 9.5 Repeated texts

A prefix and variant can produce the same deinflected text more than once:
2,015 of the 22,393 deinflections of the Japanese corpus prefixes repeat a
text, 520 of them with the same conditions. The dictionary query depends only
on the text; conditions only filter its result. The engine looks every
deinflection up, repeats included, and applies the part-of-speech filter to
each. Querying each text once per prefix and variant, and copying the result
for its repeats, gives the same results, but it was slower on the Japanese
benchmark (reference words p50 +2.5%, corpus sources p50 +4.3%, against the
same tree without it; [`benchmarks-languages.md`](benchmarks-languages.md)),
so the engine does not do it.

### 9.6 Order and grouping

Results are ordered by the comparator hoshidicts uses today: primary reading,
matched length, processor steps, trace length, standing (below), written
form equals the form looked up, the chosen frequency, dictionary rank, score,
written form equals reading, and in packs that follow references the
references' order (`lookup.confirmedOrder: "references"`) and discovery
order. Dictionary rank is the position in the request's dictionary
selection (section 9.7).

**Written form equals reading** counts only in packs whose
`capabilities.readings` is `required` (Japanese). The importer writes the
expression into an empty reading (4.5), so where readings are a spelling
variant that dictionaries give for some rows only, the key ranked the rows
without one first. wty-la-en leaves the reading empty for a headword without
long vowels and writes the macrons otherwise, so `sibi` showed sibus
("crafty") before suī and `rei` reus before rēs. Without the key, 41 of the
59 frequent Latin forms of audit-hachi-lang-la's list (PR #65's pack, wty-la-en)
show the lemma the auditor judged right first, against 25 with it. With
wty-zh-en it changes the first result of 64 of the 10,000 most frequent
words of FrequencyWords zh_cn_50k: 39 now show the traditional form the
dictionary gives as the main one (什么 → 什麼, not 孰麼), 2 an alternative
instead (里面 → 內面), and 23 another alternative.

A term's **standing** orders terms that tie on matched length, steps and
trace length. From the highest:

1. a term that both a whole-word trace (below) and a dictionary-confirmed
   reference reach;
2. a term a whole-word trace reaches;
3. a dictionary-confirmed term;
4. the matched text's own entry under `lookup.ownEntry: "afterReferences"`
   (below);
5. any other term.

A pack with `formOf: "asTerm"` follows no reference, so every term has the
last standing.

A term is **dictionary-confirmed** when a form-of reference of a row of the
matched text itself (after processors, before any rule) reached it (section
9.10): the dictionary says the matched text is a form of that term. It ranks
before a term that is not with the same matched length, steps and trace
length: for Spanish *puedo*, the rules propose *podar* and *poder* with one
step each, the row *puedo* names *poder*, so *poder* comes first. A reference
in the row of a deinflected form confirms nothing: in wty-es-en *jovencita*
is a form of *jovencito*, and *jovencito*, which the diminutive rule also
reaches from *jovencita*, is a form of *joven*; *joven* is not confirmed for
*jovencita*. A confirmed term never outranks a longer match, fewer steps or a
shorter trace.

A **whole-word trace** is one whose first rule is a `wholeWord` rule: that
rule read the matched text itself, after the processors, so its `inflected`
is the matched text and the pack names the term for exactly that word. The
term counts as reached by one whichever trace it keeps, also when the
whole-word rule's output is a row whose reference names it. Its standing
puts it before a dictionary-confirmed term at equal matched length, steps
and trace length, never before a longer match, fewer steps or a shorter
trace. kty-ko-en's row for 그는 is only `[["글다", ["formal present
determiner"]]]`, and the Korean pack's whole-word rule `particle` reads 그는
as 그 (he, that) with one step, as many as the reference: with this key 그 comes
first, at all 534 of the 69,969 positions of the Korean Tatoeba sentences
where the word is 그는. Of those positions, 1,104 change their first result,
all to a whole-word trace's term: 우리는 → 우리 (237, before 우리다), 걸 → 것
(146, before 걸다), 나를 → 나 (72), 그를 → 그 (65), 나와 → 나 (21), 마라 and 마요 → 말다
(11, before 마다). A term both reach comes first of all: Esperanto's rules read
*ĉiujn* as *ĉiuj* and, in two steps, *ĉiu*, which the row of *ĉiujn* names.
Among the 10,000 most frequent words of FrequencyWords, the key changes the
first result of 12 in Korean (the words above), 128 in Basque (127 from
*izan*, which the rows name, to *\*edun*, which the pack's auxiliary rules
name; the Basque judge counts both as the auxiliary), one in French (*qu* →
*qu'*), one in Chinese (远远 → 远, the reduplication rule, before the
traditional 遠遠) and none in German, Greek and Vietnamese, with kty-ko-en and
the packs' wty-*-en dictionaries. A pack's whole-word rules thus decide their
words against the dictionary's rows, so check them against those rows: PR
#67's Serbo-Croatian rules read *djecu*, *djece* and *braću* as *dijete* and
*brat*, and *tima* as *taj*, which now come before the *djeca*, *braća* and
*tim* the rows name (9 of hr_50k's 10,000 words).

With `formOf: "follow"`, two candidates that every key ties are ordered by
when the lookup first found their terms: the scan's prefixes from the longest
down (the long-key extension of 9.1 after them), each through its processor
variants, deinflections (section 7.4), postprocessed forms and the rows of the
selected dictionaries in order; then the terms the scan's form-of references
reach (9.10); then variant passes and their references. The order is the same
on every platform. With `asTerm` (Japanese) such ties keep the order
hoshidicts always gave them, which the standard library's `partial_sort`
decides; the Japanese parity tests pin it (section 11.3).

**`lookup.confirmedOrder: "references"`** orders two dictionary-confirmed
terms that tie on every key before discovery order by the reference that
first confirms each: the lookup reads the matched text's rows in the order of
the dictionary selection, each dictionary's rows in bank order and a row's
references in order. With `discovery` (the default) a term a rule reaches is
found during the scan, before the terms that only references reach (9.10
item 4), so it comes first: in wty-la-en the rows of *dicam* name *dīcō* and
*dica*, and the noun rule's *dica* came first. Of the 59 Latin forms above,
`references` shows the lemma first for 46 (it puts *dīcō*, *forma*, *capiō* and
*populāris* first, and *sē*, *reus* and *mentum* before *suī*, *rēs* and *mēns*,
which the bank lists second). With kty-ko-en (and `formOfIgnore: ["eumhun"]`)
it changes 353 of the 69,969 Tatoeba positions: 마세요 → 말다 and 마셨어요 →
마시다 instead of 마다, but 간다 → 갈다 and 들어 → 들다 instead of 가다 and 듣다.
Measure both values on the pack's frequent words and texts before choosing.

**`lookup.ownEntry: "afterReferences"`** ranks the matched text's own entry
(the term found as the text itself, with no trace) after the terms its own
form-of rows name. When those dictionary-confirmed terms have the own entry's
matched length and processor steps, the own entry ranks as if its trace were
as long as the shortest of theirs, with the standing after theirs: it comes
right after them, before any other term with that trace length, and a term
with a shorter trace comes before both. A matched text without form-of rows
keeps its own entry first, and so does an own entry that its own rows name.
With wty-sh-en (PR #67's pack with the `formOfNormalizer` of 9.10), 1,132 of
the 10,000 most frequent words of FrequencyWords hr_50k show their own entry
first by default and 198 with `afterReferences`; of the 33 among them that
audit-hachi-lang-sh-b judged wrong (*bilo* "pulse" for *biti*, *imam*
"cleric" for *imati*), 4 still show their own entry. With wty-yi-en it
trades: of the 1,455 frequent words the Yiddish pack's `measure.py freq`
judges, 16 turn right (*געווען* → *זײַן*, *האָב* → *האָבן*; 9,928
occurrences) and 33 turn wrong (9,000), such as *עס* "it" → *עסן* and *מיין*
"my" → *מיינען*; in the pack's three Wikisource texts the wrong first results
rise from 1,233 to 4,286 of 66,644 lookups, most of them articles, whose rows
name each other (*די* → *דאָס*, *דער* → *דאָס*). The default, `first`, keeps
today's order: the own entry first on its empty trace.

Candidates are grouped by `(expression, reading)` as today. With
`traceSelection: "first"` a term keeps the first deinflection that reached it
at its longest matched length (today's behaviour); with `shortest` it keeps
the one with the fewest processor steps, then the shortest trace, then the
first, which is how the comparator ranks them. When the pack has a
`readingNormalizer`, readings are compared after normalising (in the
candidate key and in `query_raw`'s merge); a merged result shows the reading
of the first term found, collects frequencies and pitches for every reading
it merged, and `primary_reading` is compared normalised.

### 9.7 Dictionary selection

`LookupOptions::dictionaries` is an ordered list of loaded dictionary paths.
When present, the engine resolves it into indices once per request; term,
frequency, pitch and kanji queries, the long-key length, the choice of the
frequency-sort dictionary and the rank of metadata-only terms then use only
those dictionaries, ranked in that order. A path that is not loaded is
ignored, and an empty list selects nothing, so a new profile without
dictionaries finds nothing rather than another profile's words. When absent,
every loaded dictionary is used in load order, as today. In
`lookup_dictionary()` the path restricts term matches and the long-key length
within the selection (nothing when the path is not selected), and frequencies,
pitches and rank come from the selection. In C, `select_dictionaries` makes the
choice explicit, so a zero-initialised request keeps today's behaviour and an
empty array (whose `data()` may be NULL) with the flag set selects nothing.
One engine can hold every dictionary of every language a host uses and answer
each request from the right ones without reloading.

### 9.8 Segmentation

Splitting running text into words (Hachidori's word highlighting) is done by
hosts on top of `lookup`; Hachidori's segmenter lives in its
`wasm/bindings.cpp`. A segmenter that reads no glossary text or pitches can
turn off `LookupOptions::glossary_text` and `pitches`; everything else in the
results stays the same. A pack supplies what a segmenter needs:

- `scan` segmentation: the pack's `functionWords`, around which the segmenter
  may split (Japanese particles, as today).
- `spaces` segmentation: runs of `text.pattern` are looked up at each word
  start; a span is the matched text of the best result there, which may cover
  several words (Vietnamese *học sinh*, English *look up*). A word no result
  covers is no span.
- `wordHighlighting: false` tells hosts not to offer it.

### 9.9 Kanji and character lookups

`query_kanji` takes the dictionary selection:
`DictionaryQuery::query_kanji(const std::string& kanji, std::span<const std::string> dictionaries)`
beside today's overload, which uses every loaded dictionary;
`hd_kanji_results* hd_query_run_kanji_with_request(const hd_query* q, const char* kanji, const hd_language_request* request, const hd_kanji_entry** out_entries, size_t* out_count)`
in C, which reads the request's selection fields; `hdw_kanji_with_options` in
WebAssembly. Which characters are offered for lookup is the host's decision,
made with the pack's `characterView.pattern`.

### 9.10 Form-of references

Yomitan term banks allow a definition that is not shown but points to another
term: `[term, [rules...]]`. wiktionary-to-yomitan (kaikki) dictionaries hold
hundreds of thousands of rows whose definitions are only such references
(`walked` → `[["walk", ["simple past"]]]`; kty-ko-en has 336,337 beside 36,031
lemma rows). With `lookup.formOf: "follow"` (section 4.4) a lookup reads them
as Yomitan's translator does (`_getDeinflections` and
`_getDictionaryDeinflections` in `ext/js/language/translator.js` at d3c54c1):

1. A definition is a reference when it is an array of two elements, a
   non-empty string `formOf` and an array whose strings are its rules: the
   deinflection of Yomitan's term bank schema
   (`dictionary-term-bank-v3-schema.json`), which Yomitan's importer
   enforces. Other arrays (`["", [...]]`, which the schema allows) are not
   references: a row with a reference drops them with its references (item
   5), and a row without one keeps them in its glossary.
2. For every deinflection whose form found rows (sections 9.3 and 9.4), each
   reference of each row that passes the part-of-speech filter for that
   deinflection becomes a deinflection of its own, unless one of the row's
   references carries a rule the pack's `formOfIgnore` lists (below): the
   same matched text and
   processor steps, the text `formOf` (not postprocessed), no conditions, and
   the deinflection's trace followed by one step per rule, in the
   dictionary's order. Such a step has the rule as its id and name, no
   description, and `TransformGroup::from_dictionary` set. A row without a
   part of speech, such as a form-of row of the kty-* (kaikki-to-yomitan)
   dictionaries, is followed only from a deinflection without conditions,
   such as the text as written, unless its dictionary is in
   `pos_filter_exempt` (9.4) or the pack's `untaggedTerms` is `pass`, which
   follows it from every deinflection whose conditions overlap D (9.4).
   wiktionary-to-yomitan's wty-* dictionaries give their form-of rows parts
   of speech in most of the languages it writes `rules` for (wty-es-en
   leaves 3,531 of its 1,231,655 form-of rows untagged), so those are also
   followed from forms the rules reach (*me puedo* → the row of *poderse* →
   *poder*). wty-el-en, which tags only verbs, leaves 126,455 of its 263,911
   form-of rows untagged.
3. `formOf` is looked up in the request's dictionary selection (9.7), within
   `lookup_dictionary()`'s dictionary, without the part-of-speech filter.
   When no row of the selection has that text and the pack has a
   `formOfNormalizer`, the text after its steps is looked up once more
   (below). The
   terms it finds join grouping, ordering and `traceSelection` like any other
   (9.6), with their own frequencies and pitches; when the row naming them is
   the matched text's own (no rule applied), they are dictionary-confirmed.
   One hop, as in Yomitan: the references of the rows found for `formOf` are
   not followed, so a target whose rows are all references gives nothing
   (section 16).
4. The references of the scan's deinflections are followed after the whole
   scan, as Yomitan adds its dictionary deinflections after the algorithm's,
   so where a reference and a rule reach a term with equal steps and trace
   length, the rule's trace is the one found first. The references of variant
   passes (11.4) are followed after the passes, before the terms only
   frequency and pitch dictionaries have (`LookupOptions::metadata_only_terms`).
   Both count the references' terms as ordinary matches: a pass reads only
   prefixes longer than every one of them, and the frequency and pitch rows of
   a term a reference reached are that term's, not a term of their own.
5. A row that is only references, wherever it is found, is never a term; a
   term left without rows is dropped. A row that also has other definitions
   keeps them, and its glossary is returned without the references
   (`GlossaryEntry::drop_form_of`), and without other arrays. A row whose
   arrays are all something other than references is an ordinary row, its
   glossary unchanged.

**References the pack ignores.** `lookup.formOfIgnore` lists reference rule
names. A row any of whose references carries one of them contributes no
reference at item 2: none of its references is followed, the others
included, and a row that is only references is dropped as item 5 drops any
such row. A row that also has other definitions stays a term without its
references. Rows whose references carry no listed rule are read as before.
The list is empty by default, and a pack with `formOf: "asTerm"` keeps it
empty. Two dictionaries need it:

- kty-ko-en writes a hanja's meaning-and-sound label as a headword whose
  references carry the rule `eumhun`: `["줄 수", "", "non-lemma", "",
  [["수", ["eumhun"]], ["수", ["hanja form"]]]]` (3,297 rows). A lookup of
  *줄 수 있어* matched 줄 수 over two words and followed it to the syllable 수.
  With `formOfIgnore: ["eumhun"]`, 71 of the 69,969 positions of the Korean
  Tatoeba sentences change their first result, all of them from a reference
  of such a row to the word itself or its lemma (줄 수 → 줄, 8; 갈 거 → 갈, 6;
  받을 수 → 받다, 5; 이 시 → 이, 14). The Korean judge's wrong first results fall
  from 2,204 to 2,175: the 37 these rows caused go, and 8 positions now show
  an own entry its hand verdicts count as wrong (갈 for 가다).
- wty-vi-en has a row tagged `classifier` from a classifier to every noun it
  counts (`cái` → 924 nouns, `con` → 834, `cây` → 645; 4,276 rows). With
  `formOfIgnore: ["classifier"]`, *cái bàn* takes 236 µs instead of 778 µs
  natively (*con mèo* 212 µs instead of 699 µs), the p95 of the pack's 80
  benchmark texts falls from 866 µs to 452 µs, and no first result of the 10,000
  most frequent words of vi_50k changes. Listing `Hán-Nôm` as well changes 57
  of them (*quốc* shows Quốc instead of 囻, *giác* nothing), so the Vietnamese
  pack should not list it.

The ignored rows still cost what reading them costs: a lookup decompresses
every row with references to read their rules. With an empty list the check
is one test per row.

**Normalized references.** `lookup.formOfNormalizer` is a step list, with the
step kinds of `readingNormalizer` but no `builtin` and no `alternatives`.
When no row of the selection has a reference's text (item 3; a text whose
only rows are references has rows), the text after these steps is looked up
once more, if the steps change it. The reference then names the text that
was found, which a result shows as `deinflected`; the trace is the
reference's, and the processor steps are the deinflection's. A text a row
has is never normalized. Of wty-sh-en's 1,157,944 references, 4,811 name a
text no row has, and for 1,621 of those the text without its accent marks is
a headword: `davati` → `[["dȁti", ["imperfective form"]]]`, `pokušavati` →
*pòkušati*, while the headwords are *dati* and *pokušati*. Following them found
nothing. Serbo-Croatian removes the marks after a vowel or *r*, as Yomitan's
`removeSerboCroatianAccentMarks` does:

```json
"formOfNormalizer": [
  {"normalize": "NFD"},
  {"pattern": "([aeiourAEIOURаеиоуАЕИОУрР])[\\u0300-\\u036F]+", "replace": "$1", "global": true},
  {"normalize": "NFC"}
]
```

NFD separates the marks from their letters and NFC joins the rest again. A
`strip` of every combining mark would also take the caron of *č*, *š* and *ž*
and the acute of *ć*, whose marks follow consonants. With these steps and
PR #67's pack, 21 of the 10,000 most frequent words of hr_50k show a wrong
first result instead of 54 (the Serbo-Croatian judge; 0.064% instead of 0.173%
of the list's tokens), and 29 of sr_50k's instead of 62. A pack whose
references are written as its headwords are, or whose references match
readings (wty-la-en's macron spellings are its readings), needs no
normalizer; tests/classes.json records its steps as it records other step
lists (12.1).

The importer flags each record whose row holds a reference, in the record
slot every reader since `.hoshidicts_2` skips (`src/json/form_of.hpp`); the
references stay in the glossary as the bank wrote them, and a lookup reads
them from the glossary of a row it follows them from. Dictionaries imported
before this change have no flag: their form-of rows stay ordinary terms until
they are imported again. With `asTerm` the flag is never read, so a lookup
gives the results it gave before, whichever importer wrote the dictionary.

Where hoshidicts differs from Yomitan:

- A result keeps one trace (9.6); Yomitan lists every chain that reached the
  entry, marked `algorithm`, `dictionary` or `both`.
- Yomitan's per-dictionary `useDeinflections` option, which turns following
  off for one dictionary, has no counterpart; the pack decides for every
  dictionary.
- hoshidicts applies the part-of-speech filter to the rows of a term together
  (9.4), Yomitan to each row. A reference is followed only when its own row
  passes, as in Yomitan.
- Yomitan drops every array definition and an entry left with none, so a
  row of only `["", [...]]` arrays shows nothing there; hoshidicts reads a
  row without a reference as an ordinary term and keeps its arrays (item 1).
  No dictionary measured (Jitendex, kty-en-en, kty-ar-en, kty-ko-en,
  wty-es-en) has such arrays.
- hoshidicts ranks a dictionary-confirmed term first on a tie (9.6). Yomitan
  has no such key: its `_sortTermDictionaryEntries` orders a tie of length,
  processor chain, inflection chain, exact matches, frequency, dictionary and
  score by headword length and then string comparison, so for *puedo* it
  lists *podar* before *poder*. hoshidicts breaks the remaining ties by
  discovery order instead (9.6). Yomitan has no counterpart of the
  whole-word standing, `confirmedOrder` or `ownEntry` either, and no
  `formOfIgnore` or `formOfNormalizer`: it follows every reference, as
  written.

## 10. Engine API

### 10.1 C++

```cpp
#include "hoshidicts/languages.hpp"

namespace hoshidicts {

// A parsed, immutable pack: processors, deinflector, scanning data.
class LanguagePack;

class LanguageRegistry {
 public:
  // A registry holding the packs built into the library (Japanese).
  static LanguageRegistry with_builtin();
  // Parses one pack. transforms_json may be empty when the pack has none.
  // A pack with the same code replaces the previous one. add() must not run
  // while lookups use the registry; a host that adds packs while it serves
  // lookups serialises them (Hachidori does). Returns false and sets `error`
  // (pack code, file, JSON path and reason) on any problem.
  bool add(std::string_view language_json, std::string_view transforms_json, std::string* error);
  // Loads every `<dir>/<code>/language.json` whose directory name does not
  // start with '_'.
  bool add_directory(const std::string& languages_dir, std::string* error);
  std::shared_ptr<const LanguagePack> find(std::string_view code) const;
  std::vector<std::string> codes() const;
};

}  // namespace hoshidicts

struct LookupOptions {
  // ... existing fields ...
  std::string language = "ja";
  // Ordered package paths; see section 9.7.
  std::optional<std::vector<std::string>> dictionaries;
  // Ids of optional preprocessors, optional transforms and variant passes to
  // enable for this request (pack settings with engine effects).
  std::vector<std::string> language_options;
  // Dictionaries whose terms skip the part-of-speech filter (section 9.4).
  std::vector<std::string> pos_filter_exempt;
};

class Lookup {
 public:
  Lookup(DictionaryQuery& query, const hoshidicts::LanguageRegistry& languages);
  // Kept for existing callers: the built-in Japanese pack with this deinflector.
  Lookup(DictionaryQuery& query, Deinflector& deinflector);
  // lookup and lookup_dictionary as today; options.language selects the pack.
  // An unknown language throws std::invalid_argument; it never falls back.
};

// The generic deinflector built from a pack's transforms.
class Deinflector {
 public:
  // Kept for existing callers: the built-in Japanese pack's rules.
  Deinflector();
  std::vector<DeinflectionResult> deinflect(const std::string& text) const;
  uint32_t conditions_for_parts_of_speech(std::span<const std::string> tags) const;
  uint32_t conditions_for_types(std::span<const std::string> names) const;
  // Kept for existing callers: Japanese part-of-speech conditions, and
  // NekoPara cat speech (now the Japanese pack's variant pass).
  static uint32_t pos_to_conditions(const std::vector<std::string>& part_of_speech);
  std::vector<DeinflectionResult> deinflect_neko_speech(const std::string& text) const;
  static constexpr std::string_view neko_speech = "neko speech";
  static bool is_neko_speech(const DeinflectionResult& result);
};
```

`TransformGroup` gains an `id` field beside `name` and `description`, and
`from_dictionary`, set for a step a dictionary's form-of reference names
(section 9.10). `GlossaryEntry::drop_form_of` marks a glossary whose row's
references a lookup followed; `glossary` is then the row's definitions
without them.

**Built-in packs.** The Japanese pack is also compiled into the library:
`src/languages/builtin_packs.cpp` holds `languages/ja/language.json` and
`transforms.json` as byte arrays, generated by `tools/embed-packs.py` and
committed, so Swift Package builds, which do not run CMake, have it too. The
conformance test fails when the embedded copy differs from the pack.
`LanguageRegistry::with_builtin()` starts with it, so Japanese lookups need no
files and a host that never loads a pack behaves as today. Other packs load
at run time (decision record 0002). A registry may be shared by several
`Lookup` objects; packs are immutable once added and held by `shared_ptr`, so
replacing one never frees a pack another `Lookup` still holds.

### 10.2 C

Existing functions keep their signatures and behaviour: `hd_deinflector_new()`
returns the built-in Japanese deinflector, and `hd_lookup_new(q, d)` looks up
Japanese as today. New functions:

```c
typedef struct hd_languages hd_languages;
hd_languages* hd_languages_new(void);  // starts with the built-in packs
void hd_languages_free(hd_languages* languages);
int hd_languages_add(hd_languages* languages, const char* language_json, const char* transforms_json);
int hd_languages_add_directory(hd_languages* languages, const char* path);
const char* hd_languages_last_error(const hd_languages* languages);

typedef struct hd_language_request {
  size_t struct_size;                   // sizeof(hd_language_request), so fields can be added
  const char* language;                 // NULL means "ja"
  int select_dictionaries;              // 0: every loaded dictionary; 1: exactly the dictionary_count entries
  const char* const* dictionaries;      // may be NULL when dictionary_count is 0
  size_t dictionary_count;
  const char* const* language_options;
  size_t language_option_count;
  const char* const* pos_filter_exempt;
  size_t pos_filter_exempt_count;
  int prefer_written;                   // 1: LookupOptions::prefer_written, for Japanese
} hd_language_request;

hd_lookup* hd_lookup_new_with_languages(hd_query* q, const hd_languages* languages);
// Like hd_lookup_run_with_options, for one language and dictionary selection.
// Returns NULL and points *out_error at a message (valid until the next call
// on this thread) on an unknown language.
hd_lookup_results* hd_lookup_run_with_language(const hd_lookup* l, const char* lookup_string, int max_results,
                                               size_t scan_length, const hd_lookup_options* options,
                                               const hd_language_request* request,
                                               const hd_lookup_result** out_results, size_t* out_count,
                                               const char** out_error);
// The transform id of each trace step of result i, step j; hd_transform_group
// keeps its layout for callers built against the existing header.
hd_str hd_lookup_results_trace_id(const hd_lookup_results* r, size_t i, size_t j);
// 1 when trace step j of result i is a rule a dictionary's form-of reference
// names (section 9.10), 0 otherwise and out of range.
int hd_lookup_results_trace_from_dictionary(const hd_lookup_results* r, size_t i, size_t j);
```

### 10.3 Command line

`hoshidicts-cli` gains `--languages <dir>` (default: the build's
`languages/`), given before the subcommand, and:

```text
hoshidicts-cli languages                                   list loaded packs
hoshidicts-cli deinflect <code> <text> [--transforms <file>] [--options <id,...> | --all-options]
                                                           every deinflection, its conditions and trace
hoshidicts-cli preprocess <code> <text> [--options <id,...> | --all-options]
                                                           every processor variant with its steps
hoshidicts-cli lookup --language <code> <dict>... <text>
hoshidicts-cli eval-language <code> <file.tsv> [--transforms <file>] [--dictionary <imported dir>] [--per-rule]
```

`deinflect <word>` and `preprocess <word>` with one argument and no options
keep today's human-readable Japanese output. With a code and a text,
`--stdin`, `--transforms` or an option, `deinflect` and `preprocess` print
one JSON object per line, so tools can read them as a stream; with `--stdin`
instead of `<text>` they read one input per line (UTF-8, LF) and answer each
in order with one process:

```text
{"input":"walked","results":[{"text":"walked","conditions":[],"trace":[]},{"text":"walk","conditions":["v"],"trace":["past"]}]}
{"input":"Walked","variants":[{"text":"Walked","steps":0},{"text":"walked","steps":1}]}
```

`conditions` are the names of the set condition bits in declaration order,
and `trace` holds transform ids in the order of the corpus `reasons` column
(section 12.2). `results` is in the deinflector's output order. A pack whose
`lookup.transforms` is `null` loads (it has processors only), as the
differential check's one-processor copies need.

Like a lookup without `language_options`, `deinflect` and `preprocess` turn
on no optional transform, processor or variant pass. `--options <id,...>`
turns on the ones named (for `deinflect` transforms and variant passes, for
`preprocess` preprocessors; an id the pack does not have is an error), and
`--all-options` every one, as the test files and `eval-language` run unless
a file's first line asks for the pack's defaults (section 12.2). The
results of an enabled variant pass follow the ordinary ones, with the pass
id last in their trace. An input that is not valid UTF-8 is not copied into
the output: its line is
`{"input":null,"results":[],"error":"line 2 of the input is not valid UTF-8"}`
(`"variants"` for `preprocess`), the message also goes to standard error,
and the command exits with status 1 after answering every line.

When a search reaches a bound (section 7.4), `deinflect` still prints the
results recorded before it and exits with status 0, and writes one line to
standard error after that input's line, with the bound and the chain in the
form of the conformance test's message (section 12.1 step 7):
`hoshidicts-cli: deinflect lp Rome: the search reached a bound (docs/languages.md 7.4): an output more than 32 code points longer than ...`.
`eval-language` writes the same for each corpus row whose search reaches
one, naming the file and line.

`--transforms <file>` measures another rule file with the pack:
`sources/own.json` or `sources/yomitan.json` with `eval-language`
(section 14 step 5), or Yomitan's rules in the differential check
(section 8.2). The pack is first checked with its own `lookup.transforms`
file, as `LanguageRegistry::add` and hosts load it; an error there stops the
command. `<file>` (a path relative to the working directory) then replaces
only the rules used for deinflection: its conditions, word lists and
transforms. Processors, variant passes and the rest of the descriptor stay
the pack's, and an error in `<file>` names it. `--all-options`, like
`eval-language`, turns on every optional transform of `<file>` and none of
the pack's own file. A setting's `transforms` effect that names an id
`<file>` lacks has no effect in that run, and neither has `--options` naming
a transform that only the pack's own file has (`deinflect` says so on
standard error). Settings are checked against the pack's own file only, here
as in the conformance test (section 12.1).

`eval-language` reads a corpus (section 12.2) and prints JSON. Only
deinflections of the whole source text count, never of shorter prefixes:

- `recall`: the share of `valid = 1` rows for which the term is among the
  deinflections and compatible with the row's `rule`, as the conformance test
  decides it;
- `negativesPassed`: the share of `valid = 0` rows whose term is not among
  them;
- with `--dictionary`: `falseCandidates`, the mean number of distinct
  deinflected texts per row that are headwords of that dictionary, pass its
  part-of-speech filter, and are neither the source text nor the expected
  lemma; and `firstRank`, the share of rows where a full lookup of the source
  ranks the expected lemma first;
- with `--per-rule`: for each rule, the rows only it recovers, the false
  candidates only it adds, and the negatives it breaks.

`falseCandidates` and `firstRank` average over the `valid = 1` rows;
`firstRank` looks the source up whole (scan length max(16, its length)) with
every optional processor, transform and variant pass on. For a pack whose
`formOf` is `follow`, both see the dictionary as a lookup does (section 9.10):
a deinflected text counts as a false candidate only when a row of it with
definitions passes the filter, and so does the text a form-of reference
names, when the row naming it passes the filter for the deinflection that
found it (that row may be the source's own) and the text has a row with
definitions. A row whose references carry a rule of the pack's
`formOfIgnore` names no text, and a text without any row counts by its
`formOfNormalizer` form, as in a lookup. Both apply the pack's `untaggedTerms` as a lookup does (9.4),
whatever its `formOf`. `--per-rule` gives
one entry per rule in the JSON (a cross product's rules summed): `recovers`
counts rows every matching path of which uses the rule, `falseCandidates`
the false-candidate texts every passing path to which uses it (the path to a
reference's text is the path of the deinflection that found its row), `breaks`
the negatives every matching path of which uses it.

A corpus whose first line is `# options: default` (section 12.2) is read
with the pack's defaults instead, for its deinflections and for `firstRank`'s
lookups alike, and the JSON then starts with `"options":"default"`. Any other
comment whose first word is `option` or `options` is an error, as in the
conformance test.

`benchmark-lookup` takes `--languages <dir>` and `--language <code>`
(default `ja`), so every pack's pull request can time its own lookups.

Language pull requests report these numbers for their own rules, Yomitan's
rules, their union and the final set (section 14).

### 10.4 WebAssembly (Hachidori)

Hachidori's `wasm/bindings.cpp` keeps one registry, started with
`with_builtin()`, outside the `Engine` object that `hdw_reset` rebuilds, so
loaded packs survive a reload. It exports:

- `hdw_language_load(language_json, transforms_json)` → 1 or 0 with
  `hdw_last_error`;
- `hdw_languages()` → JSON list of loaded codes;
- `hdw_deinflect(text, code)` → JSON deinflections (tests and diagnostics);
- the `options_json` of `hdw_lookup`, `hdw_lookup_dictionary`, `hdw_segment`
  and a new `hdw_kanji_with_options` accepts `language`, `dictionaries` and
  `languageOptions`. `"dictionaries": []` selects nothing. A request without
  these keys is answered exactly as today.

Engine calls are serialised in Hachidori's engine worker, and import workers
are separate instances that never use the registry.

## 11. The Japanese pack

### 11.1 How it is made

`languages/ja/transforms.json` is generated once from today's
`src/deinflector.cpp` by `tools/export-legacy-japanese.cpp`, which builds the
current deinflector and writes its groups, conditions and rules in insertion
order, with `add_irregular`'s generated rules written out. Transform ids are
the group names, which are unique. The group descriptions keep their Yomitan
attribution in the pack README, as the header of `deinflector.cpp` does today.
The pack is embedded in the library (section 10.1).

The conditions are today's `Conditions` enum in its bit order, under
Yomitan's keys, names and Japanese `i18n` (which the corpus `rule` column and
the port use): the 18 flags `v1d v1p v5d v5ss v5sp vk vs vz adj-i -ます -ません
-て -ば -く -た -ん -なさい -ゃ` as conditions without `subConditions`, then
`v1`, `v5s`, `v5`, `v` with `subConditions`. `isDictionaryForm` is true exactly for the
six tags `pos_to_conditions` maps today: `v1`, `v5`, `vk`, `vs`, `vz`,
`adj-i`. `traceSelection` is `first`. `formOf` is `asTerm`: a row whose
definitions are form-of references stays an ordinary term (Jitendex has
138,071, each a visible "⟶" redirect glossary beside one reference), and ties
every ranking key leaves keep today's order (9.6). Switching Japanese to
`follow` changes results and is the owner's decision.

The preprocessors are today's eight, in today's order, as builtins: `ja.nfkc`;
kana (two variants); emphatic sequences (two variants); full-width
alphanumerics; kanji variants; iteration marks; kanji numbers; middle dots.

### 11.2 What stays Japanese-only

- Furigana alignment by kana and the KANJIDIC split are host features keyed on
  `ruby.alignment: "kana"`.
- Pitch accent (`pitchAccent: true`) is Japanese mora pitch.
- The 18 hoshidicts auxiliary groups that Yomitan lacks (`-あげる` … `-やる`)
  stay in the pack with `source: "own"`.

### 11.3 Proof of identical results

Today's code is kept, unmodified apart from being placed in
`namespace hoshidicts_legacy`, as a reference in `tests/reference/`:
`legacy_deinflector.cpp`, `legacy_text_processor.cpp` (with the kanji-variant
table), `legacy_query.cpp` and `legacy_lookup.cpp` (the `Lookup` of 35e2dab,
with `a95758b` below), with copies of the internal headers they use
(`query_internal.hpp`, `text_processor.hpp`, `query.hpp`, `lookup.hpp`,
`deinflector.hpp`).
One change to the Japanese pipeline has been made since, in `src/` and in the
oracle alike: `a95758b` (bee-san/hachidori#658, the commit Hachidori pins)
returns, with `metadata_only_terms`, every reading that only frequency and
pitch rows have, after the terms with glossaries that match as far, not only
the terms that match further than all of them.
Forward declarations of types that shared code defines (`BlobPins`,
`memory::page_cache`, zstd's `ZSTD_DDict_s`) stay outside the namespace. The
oracle shares only code the framework pull request leaves unchanged:
`blob_file`, `hash/`, `memory/` (mapping and the page cache), `scan_index`,
`path_utils`, the glossary parser and the importer's types.
Three tests compare the new code with it and require identical output, every
field in the same order, traces compared by name and description, with each
Japanese transform id equal to its name:

- `ja-deinflect-parity`: deinflections (texts, conditions, traces) for every
  row of `languages/ja/tests/yomitan.tsv` (Yomitan's complete Japanese
  conjugation corpus, 1,446 rows, moved from `tests/fixtures/`), every row of
  `cases.tsv` (today's whole-word, historical kana and cat-speech cases), every
  prefix of every source, deep chains such as 食べ + させ × 40 + る, and
  100,000 strings built from a fixed seed by chaining rule endings onto kana,
  kanji and Latin stems. It also requires that no search of these inputs, of
  their processed variants or of their cat-speech readings reaches a search
  bound (section 7.4), and that no lookup of the sources, the deep chains and
  every tenth generated string needs more than one work budget, and prints
  how far they went: the longest chain has 44 rules, the longest output adds
  1 code point, the largest search holds 212 deinflections, the busiest
  lookup uses 7,242 units of work.
- `ja-process-parity`: processor variants and steps for the same inputs.
- `ja-lookup-parity`: `lookup()` and `lookup_dictionary()` results (matched,
  deinflected, trace, term, frequencies, pitches, preprocessor steps) on a
  committed test dictionary with term, frequency, pitch and kanji banks and a
  key longer than 16 code points, for the corpus sources and their prefixes,
  the four benchmark words and the generated strings, at scan lengths below
  and above the long key, with `neko_speech`, `metadata_only_terms`, each
  frequency order and `primary_reading` on and off; the inputs also include
  the long key itself, an inflected form of it, the long key followed by more
  text, and a prefix of it that is not a key. A selection case loads the
  test dictionary, a second Japanese dictionary and an English one; for each
  selection S (one dictionary, two in both orders) the new lookup with
  `dictionaries = S` must equal the legacy lookup with only S loaded, in S's
  order, with every option on and off, for `lookup()` and for
  `lookup_dictionary()`, and `query_kanji` with and without a selection must
  equal the legacy query's. A C smoke case passes an empty vector's `data()`
  with `select_dictionaries` set and finds nothing.

`form-of` (`tests/form_of_test.cpp`) compares the Japanese pack's `lookup()`
and `lookup_dictionary()` with the oracle's on a dictionary of form-of rows
(`tests/fixtures/form-of/japanese/`), with and without cat speech, so `asTerm`
is proved on rows the parity fixture does not have; the importer now flags
those rows and the oracle reads the same files.

### 11.4 NekoPara cat speech

`deinflect_neko_speech` becomes the variant pass `nekoSpeech` of the Japanese
pack (`ja.nekoSpeech`). `LookupOptions::neko_speech = true` keeps working and
means `language_options = {"nekoSpeech"}`; the pass applies only where it
reads more of the text than every ordinary result, as today. Its trace step
has no rule: id `nekoSpeech` (the pass id), name `neko speech` and today's
description, from the builtin; `cases.tsv` names it `nekoSpeech`.

## 12. Tests and the conformance check

### 12.1 What runs

`ctest -R language` (CMake option `HOSHIDICTS_LANGUAGE_TESTS`) builds
`language-conformance-test` and runs it once per pack directory. CMake finds
the pack directories with `file(GLOB ... CONFIGURE_DEPENDS)`, so adding a pack
adds its test, also in an existing build directory. CI runs it together with
every existing test (`HOSHIDICTS_TESTS`), the three Japanese parity tests,
`tools/check-classes.mjs` and `tools/check-yomitan.mjs`.

For every pack it checks:

1. `language.json` and `transforms.json` against the schemas in this file:
   required fields (every key of section 4's English example except
   `lookup.postprocessors`, `readingNormalizer`, `traceSelection`, `formOf`,
   `untaggedTerms`, `formOfIgnore`, `formOfNormalizer`, `confirmedOrder`,
   `ownEntry`, `functionWords`, `variantPasses`, a processor's `name`,
   `keepInput` and `optional`, and the `labels` entries), no unknown keys (per rule type, so
   `stemChange` on a `prefix` rule is an error), `host.frequencySamples`
   lists of exactly 10 words, `code` equal to the directory name,
   condition and word-list references defined, at most 32 condition bits, no
   cycles in `subConditions` or class references, unique ids, builtins known,
   `then`, display transforms and `formOfNormalizer` free of `builtin` and
   `alternatives`, `formOfIgnore` names non-empty and listed once,
   `formOfIgnore`, `formOfNormalizer`, `confirmedOrder` and `ownEntry` at their
   defaults when `formOf` is `asTerm`,
   engine-effect settings boolean, setting effects naming declared processors,
   transforms, passes, display transforms or optional capabilities, affixes
   and the texts rules and steps write of at most 64 code points.
2. Every class parses and means the same in the engine and in JavaScript, and
   every pattern and `case` step gives the same output in both on the pack's
   corpus strings. The expectations are `tests/classes.json`, written with
   Node by `node tools/check-classes.mjs <code> --write` and committed; CI runs
   `node tools/check-classes.mjs <code>`, which fails when the file is not what
   Node computes now:

   ```text
   {
     "generator": "tools/check-classes.mjs",
     "unicode": "<process.versions.unicode>",
     "classes": {"<name>": [[first, last], ...]},
     "fields": {"text.pattern": [[first, last], ...], "text.wordCharacters": [[first, last], ...]},
     "steps": [{"processor": "<id>", "step": 0, "cases": [["<input>", "<output>"], ...]}]
   }
   ```

   `classes` has every entry of the pack's `classes`, `fields` every other
   field that holds a class (by its JSON path), each as sorted, merged code
   point ranges over all of Unicode without surrogates. The fields are, in
   this order: from `language.json`, `text.pattern`, `text.wordCharacters`,
   `text.wordInternal` (when not null), `capabilities.characterView.pattern`,
   and every step's `strip` and `normalize.within` (paths such as
   `lookup.preprocessors[0].variants[0][1].strip`); then from the transforms
   file, every `stemCharacters`, `stemContains`, `stemStartsWith`,
   `stemEndsWith`, `stemNotStartsWith`, `stemNotEndsWith`,
   `stemChange.between` and `then[k].strip`/`.within`, with paths starting
   `transforms[i].rules[j]`. `steps` has, for every `pattern` and `case`
   step, its output on each input, the step applied alone. `processor` is the
   processor id for `lookup.preprocessors` and `lookup.postprocessors` (ids
   are unique across both) and the JSON path of the list for the others
   (`lookup.readingNormalizer`, `lookup.formOfNormalizer`,
   `presentation.displayTransforms.<name>`, `transforms[i].rules[j].then`);
   `step` counts a processor's steps across
   its variants in order, and is the list index for the others. The inputs
   are the sources of every deinflection TSV in `tests/`, `text.tsv` inputs,
   `lookup.tsv` texts, then the `host.sample` strings, first occurrence kept.
   `steps` lists preprocessors, postprocessors, `readingNormalizer`,
   `formOfNormalizer`, display transforms in key order, then `then` lists, and
   `fields` has their `strip` and `normalize.within` classes in the same
   order. The file is compared byte for
   byte (two-space JSON, scalar arrays and range pairs on one line, written by
   `tools/lib/json.mjs`). The conformance test computes the same with the
   engine and requires equality.
3. Every `pattern` is in the dialect of section 7.6 and compiles; no `todo`
   rules remain.
4. Every TSV in `tests/` except `gaps.tsv` passes, each with the options its
   first line gives it (section 12.2); `gaps.tsv` is run and its pass count
   printed. A TSV the contract does not name fails the check, so a misspelt
   file never goes unrun, and so do a `defaults.tsv` without the options line
   and any other comment whose first word is `option` or `options`. A pack
   with transforms needs `tests/corpus.tsv`, from a licensed source; only the
   Japanese pack's corpus is `tests/yomitan.tsv`, Yomitan's complete
   conjugation corpus, and every other pack is refused without `corpus.tsv`.
   No corpus input reaches the 4,096-variant limit.
5. Coverage: every `own` and `both` transform has at least one passing
   `valid = 1` row, and the rules no row exercises are printed.
6. `README.md` exists and has the sections of the template.
7. The search bounds (section 7.4), on the searches lookups make. The test
   looks up every corpus string (the sources of every deinflection TSV,
   `text.tsv` inputs, `lookup.tsv` texts and the `host.sample` strings) whole,
   with all its prefixes; each `host.sample` text at every cursor position,
   16 code points; and every input built from the rules' affixes (each
   rule's inflected form alone, on stems of the pack's eight most used
   letters and on its first three short words, `circumfix` and `phrasal`
   frames, `stemChange` contexts and pattern anchors, as the differential
   check builds them, section 8.2), the whole input only. Each lookup makes
   the searches `Lookup` makes, every prefix, each processed variant and each
   variant pass reading (more than a lookup with word resolution or no pass
   to try makes), with every option on and, when the pack has options, with
   its defaults. No search may reach a bound, and the searches of no lookup
   may need more work together than one budget. A pack that fails fails
   once, with the number of lookups that do and the first of them with its
   chain: the rule of each step named by its transform id and its index in
   that transform, the first and last five steps of a longer chain, and each
   text of more than 48 code points shown by its first 40. For the results
   bound it also names the three rules that made the most of that search's
   deinflections, and for the work bound the three that used the most of its
   work. Its lookups count the processors' work and the forms looked up, as a
   lookup does (section 7.4). For the loop of section 7.4 the line is (one line,
   wrapped here):

   ```text
   FAIL lp: the deinflection search reached a bound (docs/languages.md 7.4) in 23 of 39 lookups;
     the first, Rome: an output more than 32 code points longer than the text the search started
     from, after 65 steps: Rome -name[0]-> Romis -name[1]-> Romae -name[0]-> Romais -name[1]->
     Romaae -name[0]-> Romaais ... (55 more) ... -name[0]-> Romaaaaaaaaaaaaaaaaaaaaaaaaaaaaaais
     -name[1]-> Romaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaae -name[0]-> Romaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaais
     -name[1]-> Romaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaae -name[0]-> Romaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaais (dropped)
   ```

   The next four lookups that fail follow, each on a line starting "also". A
   conforming pack's line says how far its searches went, so its author sees
   how close they come:

   ```text
   ja: search bounds: 7354 lookups (1474 of corpus strings and host.sample texts, 86 at their cursor
     positions, 5794 of inputs built from the rules' affixes; 40423 texts searched) stay within them:
     the longest chain has 6 of 128 rules, the longest output adds 1 of 32 code points, the largest
     search holds 41 of 65536 deinflections, the busiest lookup uses 3298 of 1048576 units of work
   ```

   Such a loop usually comes from rules whose outputs have no conditions
   (7.2), which every rule may then apply to again; giving the outputs
   conditions ends it (`tests/fixtures/conformance/lp`).

### 12.2 Corpus format

Every deinflection TSV uses the format of today's Japanese fixture:

```text
# Source: UniMorph eng (https://github.com/unimorph/eng), CC BY-SA 3.0. 412 rows sampled with seed 1.
# category<TAB>valid<TAB>source<TAB>term<TAB>rule<TAB>reasons
verbs	1	running	run	v	ing
verbs	1	went	go	v	past
nouns	1	buses	bus	n	plural
negatives	0	bus	bu	*	*
```

- `valid`: `1` means `term` must be among the deinflections of `source`;
  `0` means it must not be.
- `corpus.tsv` must pass completely, so sampled rows the final rules do not
  reach move to `gaps.tsv`; recall is reported over `corpus.tsv` and
  `gaps.tsv` together, which is the whole sample.
- `rule`: a condition name the term must be compatible with, or `*` for any.
- `reasons`: transform ids separated by `|`, in Yomitan's forward order
  (newest first), or `*` for any trace, or empty for no transform. For
  Japanese the ids are the names, so today's fixture is unchanged.
- The source text goes through the pack's preprocessors first, as in a lookup.
- Every test file runs with every optional processor, transform and variant
  pass on (the Japanese cat-speech rows need `nekoSpeech`), as
  `eval-language` does, unless its first line asks for the pack's defaults
  (below).

`text.tsv` checks processors: `category valid input variant` (the variant is,
or is not, among the processed variants). `lookup.tsv` checks the whole
pipeline against `tests/dictionary/`: `category valid text expression matched`
(the first result has this expression and matched text), each text looked up
whole (scan length max(16, its length), 16 results). The test writes the tiny dictionary
into a stored ZIP and imports it at run time.

**The options line.** A test file whose first line is exactly
`# options: default` runs with the pack's defaults, as a lookup without
`language_options` does: no optional processor, transform or variant pass,
whatever the pack's settings default to. This holds for every test file of
this section, and `eval-language` reads any corpus the same way (section
10.3). Use it for rows that an optional feature would pass whatever their
rule does. Spanish's optional `addMissingAccents` reads *estan* as *están*,
so with every option on, *estan* → *estar* passes through the rule for
*están* even when the rule for *estan* is wrong; three broken Spanish rules
passed the conformance test this way, and their rows fail with the defaults.

A file has one mode, so hand-written deinflection rows go in two files:
`cases.tsv`, with every option on, holds the rows that need an optional
processor, transform or pass (an optional `own` or `both` transform needs one
there for the coverage check, 12.1 step 5), and `defaults.tsv`, whose first
line must be the options line, holds the rows an optional feature would
otherwise pass. Any other file takes the line when all its rows suit the
defaults: `text.tsv` when it checks that optional processors are off,
`lookup.tsv` for lookups as a host makes them by default.
`tests/fixtures/conformance/od` is laid out this way.

A `defaults.tsv`:

```text
# options: default
# Hand-written: the optional accent processor and archaic transform are off here.
# category<TAB>valid<TAB>source<TAB>term<TAB>rule<TAB>reasons
present	1	estan	estar	v	present
negatives	0	walketh	walk	*	*
```

Any other comment whose first word is `option` or `options`, in any case,
is an error, on the first line or below it, so the usual misspellings
(`# option: default`, `#Options: default`, `# options default`) never leave a
file with every option on. The conformance test prints "with the pack's
defaults" after the pass count of each file that runs with them; check that
your file has it.

### 12.3 Hachidori's checks

Hachidori runs its own contract tests over the packs it ships (settings
schema, display transforms in JavaScript, samples rendered by every theme).
They are described in Hachidori's `docs/languages.md`.

## 13. Performance budget

Japanese, measured before and after on the same machine with the same
dictionaries:

- native `benchmark-lookup` p50 and p95 for the four reference words
  (`食べました`, `走り出した`, `美しい景色`, `日本語を勉強しています`) and for the
  1,382 distinct sources of the Japanese corpus, and Hachidori's Node
  `hdw_lookup` timings for the same words: within the noise of repeated runs
  (target within 3%). Baseline at 35e2dab, GCC 14.3, Jitendex 2026-10-03:
  reference words p50 14.3 µs, p95 30.7 µs; corpus sources p50 15.4 µs,
  p95 59.3 µs.
- Hachidori's production-path benchmark (`benchmark/run.mjs` with Jitendex and
  Pixiv Light): steady-hit p50 and p95 within noise;
- engine heap after loading and WebAssembly bundle size: growth reported, the
  bundle within 5%;
- built-in pack load at engine start: under 10 ms in Chrome.

Every other pack's pull request reports, with a real dictionary and at least
50 words from real sentences:

- native `benchmark-lookup` p50 and p95, budget 1 ms p50 for a 16-code-point
  scan, and Hachidori's `hdw_lookup` p50 and p95 in WebAssembly;
- pack load time and heap after loading, in Node with the threaded and the
  single-thread builds: budgets 50 ms and 20 MB;
- for packs with `pattern` rules: the number of patterns and their heap.

A pack over budget is not merged until it is fixed or the reason is accepted
in review.

## 14. Adding a language

Steps 2, 4, 5 and 7 include checks the conformance test cannot make. Each
names the pilot pack whose audit needed it: English (#49), Spanish (#50) or
Korean (#51).

1. **Start from the template and build the tools.**
   `cp -r languages/_template languages/<code>` with Yomitan's code for the
   language. Fill in identity, `classes`, `text` and `capabilities` in
   `language.json`, starting from the language's row in the table below.
   Build `hoshidicts-cli`, which steps 3 to 7 run:

   ```sh
   cmake -S . -B build -DHOSHIDICTS_LANGUAGE_TESTS=ON -DHOSHIDICTS_CLI=ON -DHOSHIDICTS_BENCHMARK=ON
   cmake --build build --parallel 8
   ```

2. **Write your own rules first.** From grammars, Wiktionary inflection tables
   and UniMorph, write the transforms a learner needs to reach a dictionary
   headword: conjugations, declensions, plurals, comparatives, clitics,
   mutations, orthographic alternations. Use the types in section 7.3. Save
   them as `sources/own.json` and commit that alone. As you write them:

   - **Give conditions to rules that make phrasal verbs.** A `phrasal` or
     `interposedObject` rule can turn the start of any phrase into a verb, so
     give it the verb's `conditionsOut`, as Yomitan's `v_phr`: the
     part-of-speech filter (section 9.4) then drops readings that are not
     verbs. The rules it chains with then need a `conditionsIn` that accepts
     its output, and it needs one that accepts theirs, or the chain stops:
     English's interposed rule takes the `v_fw` its past rules give, and they
     take its `v_io`. English's first `interposedObject` rule had empty
     conditions and read any first word as the verb: in 20 novels, 144 first
     results started at a word with no verb entry (*all came out* → *all
     out*) and 833 at an auxiliary (*had gone out* → *have out*). Conditions
     and guard words left 5 and 291, and `verbGuardWords` took the
     auxiliaries to 0.
     A `replace` rule whose output can be any kind of word, such as English's
     placeholders (*his* → *one's*) and Old Irish's spellings, keeps an empty
     `conditionsOut`, which every part of speech passes: with `v` there, 12
     of 14 English adverbial and prepositional idioms, such as *on his own*,
     no longer showed the idiom first.
   - **Test every word list.** A list that stops a rule (`guardWords`,
     `verbGuardWords`) needs negative rows that fail without it, and a list
     a rule needs (`particles`, `followedBy`) positive rows. English's 111
     guard words could be replaced by one with conformance still passing,
     which raised the interposed-object first results in *Treasure Island*
     from 231 to 342.
   - **Count the space in stem constraints.** A lookup tries prefixes of
     the scanned text (section 9.2), and a suffix rule applies to the whole
     prefix, so its stem includes any space and the words before it. A
     short ending then fires on a word followed by a short word: English's
     plural `a` → `on` read *found a* as *found on*, and `-s` read *long as*
     as *long a* and *had its* as *had it*, 563 wrong first results in 20
     novels. Give such rules `stemNotEndsWith: "[ ]"` or `stemCharacters:
     "[^ ]"`, or split them per vowel with a minimum, and measure what that
     costs. English's constraints took all its last-word readings in the
     novels from 1,107 to 102, and its rules no longer reach 3,741 of the
     dictionary's forms inflected on their last word, such as *dry cleaned*
     → *dry clean*.
   - **Count the words in front, too.** A pronoun or clitic before a short
     form passes `stemMinLength`: Spanish *me va bien* gave *verse* first,
     because the stem of `a` → `er` in *me va* is *me v*, four code points
     (115 places in Tatoeba). Make the minimum count the verb alone: keep the
     space out of the ending's stem (`stemCharacters: "[^ ]"`) and remove the
     pronoun with a rule of its own first, or write out the forms of verbs
     whose stem is shorter than the minimum, as Spanish writes out *ir*,
     *dar*, *ver*, *ser* and *oír*, with conditions its pronoun rules take.
3. **Port Yomitan's rules.** Run `tools/port-yomitan-transforms.mjs` and map
   every `todo` (section 8.3) in `sources/yomitan.json`. Port Yomitan's
   processors into `lookup.preprocessors` and `postprocessors`. Run
   `tools/port-yomitan-tests.mjs` if Yomitan has tests for the language, and
   `tools/check-yomitan.mjs <yomitan checkout> <code>`, which runs
   `build/hoshidicts-cli`, until it passes.
4. **Build a corpus.** Take 300-2,000 inflected form → lemma pairs from a
   licensed source (UniMorph, Wiktionary through kaikki.org), add hand-written
   tricky cases and negatives, and record source, licence and attribution in
   the README. In the cases:

   - **Test phrases, not only words.** Add the frequent forms behind each
     clitic, pronoun, article and auxiliary the language puts before them:
     positive rows where the phrase has a reading, negative rows where a fix
     for the bare word must hold. A collision fixed for the word comes back
     behind a pronoun: after Spanish stopped *puedo* → *podar*, *Me puede
     ayudar* still showed *podarse* first, and *podarse* or *morarse* came
     first at 554 places in Tatoeba.
   - **Keep optional features from passing a row.** When an optional
     processor or transform also maps a row's source to its lemma, put the
     row in `tests/defaults.tsv`, whose first line is `# options: default`
     (section 12.2), and keep the rows that need the feature in `cases.tsv`.
     Spanish's optional accent processor hid three broken rules from the
     conformance test.
5. **Measure and choose.** `node tools/merge-transforms.mjs <code>` writes the
   union of `sources/own.json` and `sources/yomitan.json` to
   `transforms.json`, with each rule's `source`: `own`, `yomitan`, or `both`
   for a rule both files have (`--out <file>` writes it elsewhere). Run
   `hoshidicts-cli eval-language --per-rule` for your rules
   (`--transforms sources/own.json`), Yomitan's
   (`--transforms sources/yomitan.json`) and their union, with a real
   dictionary imported by `hoshidicts-cli import`; where Yomitan has no rules
   for the language, your rules are also the union. Remove from
   `transforms.json` the rules that only add false candidates or break
   negatives (the tool then keeps your `transforms.json` unless `--force` is
   given), and write the numbers to the README. Then:

   - **Measure with the whole dictionary.** Use the recommended dictionary
     as its release publishes it, form-of rows included, for every number:
     those rows change what a user's lookup returns. kty-ko-en has 336,337
     form-of rows beside 36,031 entries, and one was the first result at
     25.2% of the Korean Tatoeba positions that found anything. A number
     from a modified copy may follow, labelled.
   - **Count the rows without part-of-speech tags.** Count the recommended
     dictionary's rows whose `rules` column is empty, and group them by
     their first definition tag (`n`, `v`, `name`, `adv`, `non-lemma`, ...).
     wiktionary-to-yomitan leaves `rules` empty on every row for languages
     without Yomitan transforms (pt, ru, it), on every Greek row but the
     verbs', and elsewhere on names, adverbs, phrases and affixes (wty-es-en:
     1.4% of its rows). When the empty rows are every row, or whole parts of
     speech your rules produce, set `lookup.untaggedTerms` to `pass` (section
     9.4) and keep the conditions on your rules. Otherwise keep `filter`.
     Either way, run `eval-language --dictionary` on every test file with
     both values, report both, and keep `pass` only when it ranks more
     lemmas first.
   - **Check the frequent forms.** Take a frequency list whose source and
     licence you record. For each of its 10,000 most frequent words whose
     lemma a rule reaches (a form-of row of the word or the corpus names the
     lemma), look the word up as a host does and check that the first result
     with a definition is that lemma. Count a result as right only when it
     is the word's own lemma: a Spanish script that also accepted another
     form of the same lemma (*ello* for *ellos*, both forms of *él*) missed
     the most frequent wrong card. Report the count and its share of the
     list's tokens, and fix collisions with stem constraints such as
     `stemNotStartsWithText`. `languages/en/sources/lookup-batch.cpp` looks
     a word list up as a host does. Spanish *puedo* (806,048 occurrences)
     listed *podar* above *poder*; 48 of the 10,000 words had a wrong lemma
     above the right one, 14 after the fix.
   - **Check what the dictionary's references do.** Group the frequent
     words' wrong first results by their cause, and measure the fields of
     sections 4.4, 9.6 and 9.10 that address it, with the frequent words and
     with real text, before setting one:
     `formOfIgnore` when references with one rule name put wrong terms first
     or slow lookups down (kty-ko-en's `eumhun`, wty-vi-en's `classifier`);
     `formOfNormalizer` when references name spellings the headwords lack
     (wty-sh-en's accent marks); `confirmedOrder: "references"` when two
     lemmas the word's own rows name tie and the bank lists the right one
     first; `ownEntry: "afterReferences"` when a word's own entry is a
     homograph of the form its rows name. Each of these helped one language
     and hurt another (9.6, 9.10). Check the pack's whole-word rules against
     the words' own rows too: they now come first on a tie with them (9.6).
   - **Look up real text.** Look up every word of a public-domain text,
     such as a Project Gutenberg book of 50,000 words or more, as a host
     does: the text from the word to the end of its sentence.
     `languages/en/sources/make-hovers.py` writes these for Latin script
     (change its word pattern for another), and `lookup-batch` looks them up;
     it marks a result as a form-of row when all its glossaries have the
     `non-lemma` tag, as kaikki dictionaries tag them. Judge the first
     results with a definition, by script where the dictionary's form-of
     rows name the lemma and by hand for a random sample of at least 50 of
     the rest, and report the rate of wrong ones and the rules behind the
     largest groups. *Treasure Island* (68,817 lookups) found English's
     interposed-object readings, and five Spanish texts found *ellos* →
     *ello* at 95 of their 274 wrong first results.
   - **Remove a rule only for measured harm.** Never remove one only because
     no corpus row needs it: corpora miss whole classes of forms. Build forms
     from every ending the rule feeds with about ten common lemmas, put them
     in a corpus file and run `eval-language --transforms` on the rules with
     and without it; look real text up both ways too. Remove or constrain the
     rule only for false candidates, broken negatives or wrong first results.
     Korean removed eight of Yomitan's past-tense rules that no row needed:
     2,450 of 2,990 constructed past forms (먹었으나, 하였으나) lost their
     reading, and so did 30 tokens of five Wikipedia articles. Check first
     ranks too: removing one `-(으)세요` rule put 마다 above 말다 for 마세요.
6. **Fill in the host data.** `presentation`, `settings` (only if the language
   needs one), `host.recommendedDictionaries`, `host.sample`.
7. **Run the checks.** Rebuild, write `tests/classes.json`, the expectations
   the conformance test compares the engine with (again whenever a class, a
   `pattern` or `case` step, or a corpus string changes; commit it), and run
   the checks:

   ```sh
   cmake --build build --parallel 8
   node tools/check-classes.mjs <code> --write
   ctest --test-dir build -R language --output-on-failure
   node tools/check-classes.mjs <code> && node tools/check-yomitan.mjs <yomitan checkout> <code>
   ```

   Then, in a scratch copy, delete each stem constraint and exclusion you
   added, empty each word list and remove each group of its entries that has
   a purpose of its own (the auxiliaries of a guard list, its pronouns),
   write `tests/classes.json` again and run `language-conformance-test` on
   the copy; add a row where no test fails. A short script that edits a copy
   of `transforms.json` does this. 18 of 60 such edits to the English pack
   changed results with every test still passing.
8. **Open a pull request** that changes only `languages/<code>/`. Its body
   gives what the README gives (below), in the same order, with the commands
   that produced each number.

**What to measure and report.** The README's four sections, which the
template names, and the pull request body hold:

- **Sources and licences**: the source, revision, licence and attribution of
  every file in `tests/` and every rule set, and of each input you measured
  with and did not commit: the dictionary (with its sha256), the frequency
  list, sentence corpora and texts.
- **Rule provenance**: how many transforms and rules are `own`, `yomitan` and
  `both`, and each Yomitan rule left out, with the numbers that justify it
  (step 5).
- **Measurements**, all with the recommended dictionary as published:
  1. `eval-language --dictionary` on `corpus.tsv` with `gaps.tsv`, on
     `cases.tsv`, `defaults.tsv` and `yomitan.tsv`, for your rules, Yomitan's,
     their union and the final set (your rules alone where Yomitan has
     none): recall, negatives passed, false candidates and first rank, with
     every option on and with the defaults (each file as it is and a copy
     with its options line added, or removed; the numbers are the same when
     the pack has no optional feature);
  2. the frequent forms: how many of the 10,000 words a rule reaches, and
     how many of those, and what share of the list's tokens, show a wrong
     lemma first;
  3. the same for those forms behind each clitic, pronoun, article and
     auxiliary, in a sentence corpus such as Tatoeba;
  4. real text: the lookups, the wrong first results (count, rate, how they
     were judged) and the rules behind the largest groups;
  5. the performance numbers of section 13;
  6. the commands, and the scripts committed in `sources/`, that produce
     every number above.
- **Known gaps**: the forms the rules do not reach and the wrong first
  results that remain, each with its count.

Checklist for reviewers:

- Only the pack directory changes; conformance and the differential check
  pass; there are no `todo` rules.
- Every corpus file, dictionary, frequency list and text has a source and a
  licence, and nothing from the dictionaries, lists or texts is committed.
- Every measurement uses the recommended dictionary as published and
  reproduces with the committed scripts.
- `lookup.untaggedTerms` is `pass` only when the recommended dictionary
  leaves `rules` empty on every row or on whole parts of speech the rules
  produce, and `eval-language` is reported with both values (step 5).
- `formOfIgnore`, `formOfNormalizer`, `confirmedOrder` and `ownEntry` are set
  only with measurements of the pack with and without them (step 5).
- Recall, false candidates and first rank are reported for your rules,
  Yomitan's, their union and the final set, with every option on and with
  the defaults.
- `phrasal` and `interposedObject` rules have the verb's `conditionsOut`, and
  the rules they chain with accept it; a `replace` rule has a `conditionsOut`
  only when its output is always that kind of word. Every word list, stem
  constraint and exclusion has a row that fails without it.
- Short endings do not fire on a word followed by a short word, and
  negative rows show it.
- The cases have phrases with clitics, pronouns, articles and auxiliaries
  before the frequent forms.
- Rows that an optional feature would pass anyway are in `defaults.tsv`,
  and the rows that need one are in `cases.tsv`.
- The wrong first results of the frequent forms and of real text are
  counted, and those that remain are in Known gaps.
- No rule was removed only because no corpus row needs it; each removal has
  its constructed-form and real-text numbers.
- No rule produces a wrong lemma on the negatives, and the performance
  numbers are within budget.

### 14.1 Starting points

What Yomitan has for each language at d3c54c1, what the pack needs beyond
literal rules, and the recommended text settings (`scanStart`,
`searchResolution`, `segmentation`). These are starting points; a pack author
who measures better values uses them and says why.

| Code | Yomitan rules | Yomitan processors | Beyond literal rules | Start / resolution / segmentation | Notes |
| --- | --- | --- | --- | --- | --- |
| en | 137 (98 literal) | capitalisation | `phrasal`, `interposedObject` | word / word / spaces | Hyphens and apostrophes separate words: `lookup.tsv` cases *minute walk* → minute (from *five-minute*), *mother’s house* → mother; `cases.tsv`: *put Mary’s coat on* → put on. |
| es | 545 (518 literal) | capitalisation | `stemChange` with `stemStartsWithText` (jue, hue), `pattern` (reflexive) | word / word / spaces | `cases.tsv`: *huele* → oler, *juego* → jugar. Yomitan blocks the stem change before ñ (*sueña* → no *soñar*); a pack rule finds *soñar*: list it as a difference. |
| ko | 2,682 (one Yomitan defect) | Hangul disassemble/assemble (`keepInput: false`) | builtins | cursor / character / spaces | No particle rules: nouns are reached by shortening, so character resolution is needed. Add a `lookup.tsv` case 학교에서 → 학교. |
| fr | 2,672 literal | capitalisation, apostrophe variants | none | word / word / spaces | The apostrophe separates words: `lookup.tsv` case *homme est là* → homme (from *l’homme*); elided articles and pronouns (l’, d’, qu’) need own rules. |
| de | 144 (74 literal) | capitalisation, ß | `circumfix`, `pattern` (separated prefixes) | cursor / character / spaces | Character resolution finds parts of compounds. |
| it | none | capitalisation, accents, apostrophed words | own rules only | word / word / spaces | |
| pt | none | capitalisation (descriptor only) | own rules only | word / word / spaces | Nothing in Yomitan. |
| ru | none | capitalisation, ё → е, stress marks | own rules only | word / word / spaces | |
| uk | 3,023 (2,959 literal) | capitalisation, stress marks, apostrophe variants | `stemChange`, `pattern` (fleeting vowel), `stemContains` | word / word / spaces | `wordInternal`: the apostrophes; `lookup.tsv` case *м’ясо свіже* → м’ясо. |
| zh | none | radical normalisation; pinyin reading normaliser | `readingNormalizer` | cursor / character / scan | Hanzi character view; ruby `syllable`. |
| ar | 7,157 (537 literal) | diacritics, tatweel, NFKC, hamza, alif maqsura | `circumfix` cross-product, stem constraints | word / word / spaces | Right to left; `joinedScript`. |
| el | 6 (5 literal) | capitalisation, double acute accents (`pattern` with `repeat`) | `prefix` with `then` | word / word / spaces | Final sigma needs the full case mapping. |
| grc | 55 literal | capitalisation, diacritics, Latin to Greek | none | word / word / spaces | |
| la | 8 literal | capitalisation, diacritics, diphthongs | none | word / word / spaces | |
| eo | 24 literal | capitalisation | none | word / word / spaces | |
| eu | 75 literal | capitalisation | none | word / word / spaces | Agglutinative: long traces. |
| ga | 7 literal (eclipsis) | capitalisation | none | word / word / spaces | Lenition is not in Yomitan. |
| sga | 70 (43 literal) | capitalisation, diacritics | `replace` | word / word / spaces | Orthographic replacements repeat texts, and each repeat is looked up (section 9.5): time the lookups. |
| ka | 16 literal | none | none | word / word / spaces | Yomitan never applies them (`kat` key). |
| sq | 94 (88 literal) | capitalisation | stem constraints | word / word / spaces | |
| tl | 635 (135 literal) | capitalisation, diacritics | `circumfix`, `stemChange`, `pattern` (reduplication), `replace` | word / word / spaces | |
| sh | none | capitalisation, accent marks, diacritic alternatives | own rules only | word / word / spaces | `alternatives` multiplies variants. |
| vi | none | capitalisation, tone placement (builtins) | own rules only (little inflection) | word / word / spaces | Words span syllables; segmentation spans may cover several words. |
| yi | 83 (23 literal) | diacritics, ligatures (`keepInput: false`); final letters (`keepInput: false`), ligatures (postprocessors) | `stemChange` | word / word / spaces | Right to left. Ligatures: seven `map` steps with `at: "first"`. |
| aii | none | Syriac diacritics | own rules only | word / word / spaces | Right to left; `joinedScript`. |

## 15. Working on packs in parallel

- A pack pull request touches only `languages/<code>/`. There is no list of
  languages to edit anywhere, so two pack pull requests never conflict.
- The framework pull request includes every construct section 8 and the table
  above name, so the first 25 packs need no framework change.
- Anything else outside a pack (a new builtin, step or rule type, a schema
  change, a fix in the pipeline) is a framework change. Open an issue
  describing what the language needs and why the existing types cannot
  express it; the framework maintainer batches such changes, updates this
  file, and tells pack authors to rebase.
- Pack pull requests rebase on `main` before merging; because packs do not
  overlap, a rebase never needs conflict resolution.
- Schema changes are additive within `schema: 1`. A breaking change bumps
  `schema` and the conformance test accepts both versions until every pack is
  migrated.

## 16. Known limits

- **One regular expression is not bounded inside.** The work budget (7.4)
  counts the code points a `pattern` reads, not the steps the regular
  expression takes on them. A pattern with ambiguous repetition, such as
  `(?:a+)+b`, which the dialect allows (7.6), can take exponential time on
  one text of a lookup's length or longer: libc++ (WebAssembly, Apple,
  Android) gives up after 4,096 steps per code unit and the rule or step
  does not apply, and libstdc++ never gives up. Review and the conformance
  run of a pack's pull request are what keep such patterns out; write each
  repeated part so that only one way of repeating it can match.
- **The work budget is per lookup.** A host request that makes many lookups,
  such as segmenting a text into words, gets a budget for each (7.4).
- **No morphology.** Deinflection proposes forms; it does not analyse.
  Agglutinative languages (Korean, Basque, Georgian) produce long traces and
  some false candidates, which the dictionary query and part-of-speech filter
  prune.
- **Tone and stress are not pitch accent.** A future capability could describe
  Chinese tones or Russian stress; today they are visible only in readings and
  IPA.
- **Clitics are deinflected, not segmented.** Arabic `وَ`, `بِ`, `ال` written
  together with a word are removed by rules, not by word splitting.
- **The pattern dialect is small.** It excludes lookbehind, Unicode properties
  and shorthand classes so that one string means the same in C++ and
  JavaScript; Yomitan rules that use them are rewritten with stem constraints
  or dedicated types.
- **Character classes have no script property**; packs list ranges.
- **Form-of references** (Yomitan's `[term, [rules]]` definitions) are
  followed only by packs whose `formOf` is `follow`, and only in dictionaries
  imported since the importer flags them (section 9.10). A result shows one
  trace where Yomitan lists every chain.
- **One hop.** wiktionary-to-yomitan writes some spelling variants as
  references to forms that are themselves only references (*fué* → *fue* →
  *ser*); one hop, as in Yomitan, reaches nothing there. Following such
  chains up to three hops (branch `framework/form-of-chains`) gives *fué* →
  *ser* and resolves old spellings (*dió*, *vió*, *tí*), but on Spanish text
  it also puts new wrong lemmas first (*las jugadas* → *jugársela*,
  *gratísima* → *gratis*), so it is not enabled.
