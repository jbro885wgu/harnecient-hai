# 29. Reading check for the grade-one school pilot: design (2026-12-13, claude)

Status: BUILT 2026-12-13 (commit 366b258). The owner accepted the proposals R1 to R4 (see section 8): R1 lookup only, the card and the deck say so; R2 a reading row never gates the grade; R3 the script writes the passages and the judge checks all 48 files, but no person has yet read all 24 passages (the owner review is still open); R4 a retake on set B, like the quiz.
Opens: book 28 section 6 (rephrased items) and the card line "reading: not tested".

## 1. What "reading" can honestly mean for hai
hai has no language model. It matches whole words against a ledger of taught meanings. So the only reading it can show is EXTRACTION: given a short passage, find the answer that the passage states. It cannot show comprehension: inference, paraphrase, or a question whose answer is not written in the passage. The card and the deck must say "passage lookup", never "reads".

## 2. The item
- A passage of 3 to 5 sentences. Every word is either a taught word of the same unit or a stop word (the, a, is, and...). Checked by a script, not by eye.
- Two questions per unit. Each has 4 options. Each option is a word that appears in the passage (so a wrong option is a real word from the text, a distractor that needs care, not a random word).
- Exactly ONE option is in the passage's answer position for the question. The judge checks that no other option makes the same answer true.
- Files: `chat/curriculum/grade1-core/<Course>/unitK.reading.pdl` (passage and questions) and `unitK.reading.key.pdl` (the key). Same shape as the quiz files.

## 3. How hai answers
A reader op takes the passage and a question, and picks the option whose word appears in the passage. It uses the same whole-word matching as the chat engine. If no option appears, it abstains, and that counts as wrong.

## 4. Scoring and the school
- A new ledger row `READ|ts|grade|course|unit|correct|total|set`, written by `hai_school read <grade> <Course> <unitK>`, same pattern as QUIZ.
- Pass mark: the same 70 as the quiz (proposed, section 6 of book 28).
- The card gets a line per unit: `reading 2/2 PASS (passage lookup)`.
- A reading row does NOT change the gate (proposal, see decision R2), so the gate never claims reading.

## 5. Judge (script, independent of the generator, same method as the quiz judge)
1. Every passage word is a taught word of the unit or a stop word.
2. Every key option appears in the passage.
3. No distractor makes the key true (checked by the reader: the reader must pick the key and no other option).
4. Negative control: one planted wrong key must be caught.

## 6. Tests (cases that can fail)
- The reader picks the key on the pilot fixture (hand values written before the run).
- Control: a passage with the key word removed makes the reader abstain (counts as wrong).
- Control: a question whose answer is not in the passage is refused by the judge.

## 7. Effort and limits
- Build: medium (the reader is a small C op or a verb in hai_school; generator script like the quiz one; judge script). Content: 24 passages, 48 questions, reviewed by the owner.
- Limit: this measures lookup. A child who copies the words without understanding passes. That is the honest limit and it stays on the card.

## 8. Owner decisions
- **R1.** Is passage lookup enough to call the pilot's reading "shown", or should the deck say "lookup only" in the title? (Proposal: say lookup only.)
- **R2.** Does a unit need its reading pass to count as passed? (Proposal: no. The gate stays on quizzes and tests; reading is reported, not gating, until R1 is decided.)
- **R3.** Who writes the passages: the same deterministic script as the quizzes, or the owner by hand? (Proposal: the script, then the owner reads all 24.)
- **R4.** Does a failed reading check get a retake on set B like quizzes? (Proposal: yes, same rule.)

**Decided (2026-12-13, owner: "SURE JUST DO IT", claude judges):** R1 = yes, lookup only. R2 = yes, reading does not gate. R3 = the script writes, the judge checks; the 24 passages still need a human read. R4 = yes, set B retake.

## 9. Routing note (same day, measured)
The school routing rule was refit on 20 training goals: 0.85 with margin 0.40 gave 16 right and no wrong fire on training. On 20 held-out goals it gave the same result as the current 0.30 rule (11 right, 4 wrong fires, 5 misses). The wrong fires are on other entries (relay_type, build_gated, commit_scoped, cpu_status) and the margin does not remove them. The rule is not changed. The fix belongs to the other entries' keywords, not to the school threshold.

## Update 2026-12-13 (later): the human read of the 24 passages (R3) is done
- Every passage (set A and set B, 48 files) now opens with one plain sentence naming the same three lesson words; the old fragments with a pointing "it" are gone (commit `0cc1b5f`). Still lookup only (R1); keys unchanged.
- Checked by an independent script that maps each key letter to its option and finds that text in the passage: 48 files, 0 failures; a rotated-key control fails. `hai_school_reading` 10 of 10.
- Limit: a read for sense, not by a teacher. A teacher's read of the 24 passages and the wording of the three-word sentence is still the owner's.
- Still open (not done): the routing rule (held-out misses unchanged; needs new keywords, not a threshold), owner decisions A to E in book 28 section 6.
