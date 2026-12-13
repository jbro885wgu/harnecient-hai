# grade2-core: provenance, 2026-12-13 (claude)

What this folder is: grade 2 of the school pilot (book 28), eight courses x three units x six terms (144 terms), the same shape as grade1-core.

## Who made what
- **Lessons (course.pdl, unitN.lesson.pdl):** drafted by the free worker `cline` (one job per course, $0.00, about 1 minute each; one job at a time). Task text per course adapted from the grade 1 task, with the grade 1 terms of that course listed as "do not use".
- **Items (quizzes, course tests, final, readings, sets A and B):** made by `ops/hai_school_items` (a fixed rule, not a model). Judged by an independent script (608 items, 0 failures; a rotated key is caught; the same judge passes the committed grade 1) and the readings by a second one (48 files, 0 failures). Case `hai_school_items` shows the generator reproduces grade 1 exactly.
- **Whole grade:** case `hai_school_grade2core` 62/62 (24 lessons, 24 quizzes, 8 tests, the final, the gate).

## Judging the lesson drafts
A script checked each course: 6 DEFINE lines per unit, 18 distinct terms, 1-2 lowercase words, meaning at most 25 words with no `|`, no grade 1 term of the same course. A second, global check found terms repeated ACROSS courses or grades (the bank holds one word once): 11 duplicates. I read every line.

## Hand fixes (everything I changed after the worker)
- LunchRecess: the first draft was rejected (terms were verb phrases like "use fork" and the meanings were commands); a second job with a stricter task (nouns, definitions, no commands) was accepted.
- PE: `warm-up` -> `warm up`, `cool-down` -> `cool down` (a hyphen breaks hai's whole-word matching).
- 11 duplicate terms replaced by a new term and a meaning I wrote: Math compare -> greater than; Reading contrast -> antonym; Art detail -> shading; LunchRecess fruit -> apple; LunchRecess line -> lunch line; SocialStudies mountain -> plain and river -> coast; Science roll -> boil; PE rule -> fair play; PE slide -> glide; Music stem -> sharp.
- Science: the worker wrote lowercase meanings; the first letter was capitalised (3 files).

## Not done / limits
- `standards.tsv` per course was added the same day (Math, Reading, Science mapped by cline and judged; the other five all NONE); see `../standards/SOURCES.md` for the source and the weak matches.
- Like grade 1, many meanings repeat the term ("A seed grows into..."), which makes a quiz partly a lookup; same limit as book 28 section 2 and book 29 R1.
- LunchRecess meanings and a few Music/PE terms are simple; a teacher's read is still the owner's (book 28 section 6).
- The grade 2 lessons use words the grade 1 bank does not hold; loading both grades into one ledger gives 288 taught words (cap 512).
- No human has read the 24 reading passages of grade 2.
