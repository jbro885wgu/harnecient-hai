# grade3-core: provenance, 2026-12-13 (claude)

Grade 3 of the school pilot: eight courses x three units x six terms (144 terms). With grades 1 and 2 the bank holds 432 taught words (cap 512); grade 4 would overflow the cap and needs it raised first.

## Who made what
- **Lessons:** drafted by the free worker `cline` (one job per course, $0.00, about 1 minute each, one at a time) from a task text that asks for nouns with definitions (not commands, no hyphens) and lists every earlier-grade term of the course as "do not use".
- **Items (quizzes, tests, final, readings, sets A and B):** made by `ops/hai_school_items` (a fixed rule, not a model); judged by an independent script (608 items, 0 failures; a rotated key is caught) and the readings by a second one (48 files, 0 failures).
- **Cases:** `hai_school_grade3core` 86/86 (24 lessons, 24 quizzes, 24 talk checks, 8 tests, the final, the gate), `hai_school_allgrades` 80/80 (all three grades in one ledger).

## Hand fixes (everything I changed after the worker)
- 16 terms repeated across the bank (the bank holds one word once) and were replaced with a new term and a meaning I wrote: SocialStudies climate -> landform; PE court -> gym; SocialStudies court -> judge; LunchRecess energy and fruit (see the log below); PE field -> stadium; LunchRecess fruit; Music pattern -> repeat sign; Reading perspective -> viewpoint; LunchRecess relay -> tetherball; PE rest -> recovery; PE rule -> leadership; LunchRecess score -> tournament; Reading timeline -> flashback; Music triangle -> maracas; Reading voice -> tone; PE water -> hydration; PE whistle -> referee.
- My first replace used `sed` on a term that the worker had also used in the same file and left duplicates in LunchRecess unit 1; that file was rewritten by hand (mineral, grain, protein, dairy, calorie, nutrient). Lesson: a replace by term name hits every line with that term.
- Music round: the worker's meaning was ungrammatical; rewritten.

## Limits
- PE is the weakest course (equipment words like cone, hoop, mat, shoe, sock); a teacher should replace several terms.
- No `standards.tsv` yet unless a later commit adds it. No human has read the lessons or the 24 reading passages.
- Many meanings repeat the term ("A seed grows..."), so a quiz is partly a lookup (the same limit as grades 1 and 2). The talk check asks the terms through the real chat path, four phrasings each.
- Across all 72 units the talk check is 1799 of 1800: "what are rules" on grade 1 LunchRecess `rule` is answered about the exact taught word `rules` (grade 1 has both), which is right.

## Fix log (copied from the working file, in the order made)
- HAND FIX: SocialStudies/unit1.lesson.pdl: climate -> landform (duplicate term across the bank)
- HAND FIX: PE/unit3.lesson.pdl: court -> gym (duplicate term across the bank)
- HAND FIX: SocialStudies/unit2.lesson.pdl: court -> judge (duplicate term across the bank)
- HAND FIX: LunchRecess/unit1.lesson.pdl: energy -> protein (duplicate term across the bank)
- HAND FIX: PE/unit3.lesson.pdl: field -> stadium (duplicate term across the bank)
- HAND FIX: LunchRecess/unit1.lesson.pdl: fruit -> vitamin (duplicate term across the bank)
- HAND FIX: Music/unit2.lesson.pdl: pattern -> repeat sign (duplicate term across the bank)
- HAND FIX: Reading/unit3.lesson.pdl: perspective -> viewpoint (duplicate term across the bank)
- HAND FIX: LunchRecess/unit2.lesson.pdl: relay -> tetherball (duplicate term across the bank)
- HAND FIX: PE/unit2.lesson.pdl: rest -> recovery (duplicate term across the bank)
- HAND FIX: PE/unit3.lesson.pdl: rule -> sportsmanship (duplicate term across the bank)
- HAND FIX: LunchRecess/unit2.lesson.pdl: score -> tournament (duplicate term across the bank)
- HAND FIX: Reading/unit2.lesson.pdl: timeline -> flashback (duplicate term across the bank)
- HAND FIX: Music/unit2.lesson.pdl: triangle -> tambourine (duplicate term across the bank)
- HAND FIX: Reading/unit3.lesson.pdl: voice -> tone (duplicate term across the bank)
- HAND FIX: PE/unit2.lesson.pdl: water -> hydration (duplicate term across the bank)
- HAND FIX: PE/unit1.lesson.pdl: whistle -> referee (duplicate term across the bank)
- HAND FIX: LunchRecess/unit1.lesson.pdl: protein -> grain (second pass: first replacement collided)
- HAND FIX: LunchRecess/unit1.lesson.pdl: vitamin -> mineral (second pass: first replacement collided)
- HAND FIX: PE/unit3.lesson.pdl: sportsmanship -> cooperation (second pass: first replacement collided)
- HAND FIX: LunchRecess/unit1.lesson.pdl rewritten by hand (my replace-by-sed also hit the worker's own protein and vitamin lines and left duplicates): mineral, grain, protein, dairy kept in spirit; calorie and nutrient added
- HAND FIX: Music/unit2.lesson.pdl line 3 tambourine -> maracas (the worker already had tambourine)
- HAND FIX: PE/unit3.lesson.pdl cooperation -> leadership (LunchRecess already has cooperation)
- HAND FIX: Music/unit3.lesson.pdl round: meaning rewritten (the worker's sentence was ungrammatical)
