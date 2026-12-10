# 28. Vocabulary grade tests: what "grade level" means for hai, the SAT-style pass rule, and the baseline report card (DESIGN, 2026-12-10)

**DESIGN, except section 2 (OBS, measured today).** Labels: **OBS** (run or counted today), **DESIGN**, **OPEN** (the owner decides before anything is built), **NOT BUILT**.

## 0. The owner's words (2026-12-10)
> "i actually just want a report (and proof) of the 'sophistication / grade level' of the vocab. i wanted to create 'Tests' for each grade, where it has to do sat like standardized test to officially 'pass' a grade. maybe we design that first then show its report cards"

So: (1) a grade level for hai's vocabulary, (2) one test per grade, SAT-style, with a pass mark, (3) report cards, after the design is agreed.

## 1. The honest frame (read this first; DESIGN)
hai does not learn words by reading. It has **meanings written into it**: the shipped packs (`chat/data/packs/*.pdl`, DEFINE rows) and what a person teaches it (`/teach`, `/say`, the ask). It has **keywords** that trigger replies (`chat/data/concepts.pdl`), and a keyword is NOT a meaning.

So a grade test cannot measure a child's reading. It measures two things and must say so on every report card:
- **coverage:** does the bank hold a meaning for the test word? An unknown word is answered "I do not know", which counts as WRONG. hai never guesses.
- **matching:** when it holds the meaning, does it pick the right option among the choices?

A "pass" therefore means "the bank holds and matches at least the pass mark of this grade's words". It proves the bank, not general intelligence. Section 6 (OPEN, item A) asks whether v0 is acceptable on that basis.

## 2. The baseline card (OBS, counted 2026-12-10 from the repo files)
| What | Count | Where / how counted |
|---|---|---|
| Distinct words with a meaning held | **31** | DEFINE rows of `packs/lyfedesk.pdl` (9) and `packs/physics.pdl` (22), distinct word column |
| Built-in keywords (no meaning attached) | **24** | `concepts.pdl`, keyword column of the 5 CONCEPT rows |
| Stopwords | 81 rows | `stopwords.pdl` |
| Words taught in the live window's `main` session | **0 DEFINE rows, 7 TURN rows** | `window/state/chat.ledger` (read only); the `house` answer you saw came from the lyfedesk pack |

**Proxy length bands for the 31 held words (DESIGN assumption, NOT a reference list):** letters 3-4: 3 words; 5-6: 11; 7-8: 8; 9-10: 8; 12: 1. Word length is a crude sophistication proxy. It is shown only because nothing better exists in the house yet (section 3).

**Expected result today, if a grade test were run now (DESIGN, not run):** hai would pass no grade above the first, because most grade words have no meaning in the bank. This is the point of the baseline: the report card will start low, and the pass rule decides what "passing" costs.

## 3. Where the grade of a word comes from (OPEN, item B)
The house has no graded word list (searched 2026-12-10: no Dale-Chall, frequency or lexile file; the grep hits were unrelated "grade" uses). Options:

| Option | What it is | Licence / cost | Recommendation |
|---|---|---|---|
| A. A published graded list (Dale-Chall, Common Core word lists) | a fixed grade per word | the published lists are copyrighted; check before copying the rows | not yet: licence check first |
| B. Our own frequency list from public-domain books | count words per grade-band text (Project Gutenberg, public domain), rank, bands by rank | public domain input, reproducible, we own the output | **recommended** for a licence-clean reference; needs a corpus and an op |
| C. Length proxy (section 2) | bands by letters | free, instant, weak | interim only, labelled "proxy" on every card |

## 4. The grade tests (DESIGN, SAT-style but ours)
- **Grades 1 to 12.** Each grade has a **fixed bank of 40 items** written by us (never SAT or other copyrighted questions). Items are frozen before any run and stored in a data file (`chat/tests/grade<N>.items.pdl`).
- **Item types (v0):** (a) word to meaning, four choices: which option is the meaning of the word; (b) synonym, four choices: which option is closest in meaning. No sentence-completion in v0: hai cannot parse sentences yet.
- **Distractors** are meanings of other words of the same grade, so a wrong choice is plausible and not silly.
- **Answer key** lives in a separate file (`chat/tests/grade<N>.key.pdl`) that the chat never reads. The runner feeds hai the item text through `turn` only.
- **Pass mark (OPEN, item C; proposed):** 30 of 40 (75%) correct for a grade. A **level** is the highest grade passed in order, with no gap below it (grade 3 is not a level if grade 2 failed).
- **Report card per grade:** items, correct, wrong, "I do not know" (unknown), pass or fail, the list of missed words, and the proxy band of each missed word.

## 5. Controls that make a pass or fail mean something (DESIGN; each can fail)
- **Floor:** an empty bank (no packs loaded) must score 0 on every grade. If not, the runner is cheating.
- **Ceiling:** a bank holding every key meaning must score 100%. If not, the matcher is broken.
- **Key shuffle:** with the key shifted by one option, the score must fall. If it does not, the runner ignores the answers.
- **Leak check:** the chat's ledger must not contain the key file's text. A grep check.
- **Sabotage of the matcher:** a mutant that answers the first option always must fail the grade it should fail.

## 6. Decisions for you (OPEN)
- **A. What does a pass mean in v0?** (i) bank coverage and matching only, as designed above; or (ii) also a rephrasing test (a taught word asked a different way must still be answered), which is a bigger build. Recommend (i) now, (ii) next.
- **B. Which grade reference?** Recommend option B in section 3: our own list from public-domain text, reproducible. Option C only as a labelled interim.
- **C. Pass mark and level rule:** recommend 75% per grade and "highest grade passed in order".
- **D. Who writes the 40 items per grade?** Recommend opencode drafts them from a fixed brief and a hand-value key we check by script; you read the items for grades 1 to 3 before any run.

## 7. Steps after you decide (DESIGN; nothing done)
1. Build the reference (B) or take the proxy (C) as stated; write it into the chapter.
2. Pilot grades 1 to 3 only: 40 items each, judged by script, read by you.
3. Case `hai_grade_tests`: floor, ceiling, key shuffle, leak check, one sabotage. Then the first report cards (grades 1 to 3), with OBS numbers only.
4. Grades 4 to 12 after the pilot is accepted.

## 8. External references
- hai code: `ops/hai_chat_core.c` (replay, DEFINE, unknown-word ask), `chat/data/packs/` (the meanings), `chat/data/concepts.pdl` (keywords).
- The bug that shapes item (d) of section 1: a question typed while hai waits for a meaning is stored as the meaning (`cases/hai_train_validate.pdl`, one red check, commit `bc2851d`). A grade test must not run until that rule is decided, because a test answer could be stored as a meaning.
- Earlier proof of the same kind: `book/22-teaching-hai-the-levers-2026-11-23.md`.
- Report of today's train and validate proof: XO `32.Dec/dec-10/1.hai-train-validate-proof-report.md`.
