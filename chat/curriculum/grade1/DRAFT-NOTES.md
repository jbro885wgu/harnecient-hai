# Draft pilot notes (same-course distractors)

Made by a script, not by the worker: the first worker run (opencode seaglass-alpha-free, same brief) read its inputs and stopped with no files and no DONE. It is recorded as RAN, FAILED. The script is scratch only.

How the items were built:
- Lessons: copied from the previous draft (verbatim pack meanings, unchanged).
- Each word has 9 words in its own course. Quiz items use wrong options from the next 3 words of the same course in course order (offsets +1, +2, +3, wrapping inside the course). Test items use offsets +4, +5, +6, so no test distractor repeats a quiz distractor for the same word.
- The correct option is placed at a letter chosen by a fixed rule (spread across A to D).
- Final: the same 12 words as the previous draft (6 Desktop, 6 Science). Each item's wrong options come from its own course, offsets +1, +2, +3.

Checked:
- Judge (scratch): 0 failures. Every lesson meaning verbatim; every option verbatim; every key points at its word's meaning; counts right.
- Same-course: no wrong option comes from the other course.
- Ceiling run with hai_school: every quiz 3/3 (or 100%), every test 9/9, final 12/12, gate PASSED.
- Planted wrong key: quiz 2/3 FAIL, gate exit 6, judge names it.

Weaknesses that remain:
- Each course has only 9 words, so the same 9 meanings are the only pool. A learner who knows the course can still see a small set of options.
- Quiz size is still 3 items per unit (see book 28 section 1b: bigger courses come with the college ladder).
