# grade1-core: DRAFT, grade 1, eight courses (not yet reviewed by the owner)

Courses: Reading, Math, Science, SocialStudies, Art, Music, PE, LunchRecess. Each has course.pdl and three lesson files of six DEFINE rows (144 terms).

How it was made (for future agents; this is the strategy that worked):
- One course per free-worker job, with cline (`cline -t 240 --cwd <job folder> "<task>"`, niced, one at a time). A single job for all eight courses was tried first with opencode (seaglass-alpha-free) and stopped after reading the pack files, with no files written (RAN, FAILED).
- Each job wrote exactly the four files asked for. The worker's own report was NOT used as evidence; the files were read and judged.
- Judge (scratch script): course row format, 6 rows per lesson, 3 fields per row, no `|` in meanings, meanings at most 25 words, no duplicate term in the grade.
- Four homonyms across courses (balance, blend, rhythm, space) were renamed to course-specific terms (picture balance, color blend, visual rhythm, picture space, personal space). The bank keys one meaning per word, so a duplicate would clash.
- Load check: all 24 units load through hai_school lesson into a scratch ledger; 144 DEFINE rows result.

What this is NOT:
- The terms and meanings come from the model's knowledge of a typical US grade-1 year. They were NOT matched to the published Common Core, NGSS or state standard text. That match is the next step before any real school use.
- No quizzes yet. Quizzes need items with four options drawn from the same course (see book 28 section 6, pilot construction).

## Standards match (2026-12-11)
Each course has `standards.tsv`: one row per term, a code from the subject's list or NONE, and a reason. Math 17/18 mapped, Reading 11/18, Science 4/18, the other five subjects NONE. The judgment is a model's, checked by a script for codes and order and read line by line; the titles are from an unofficial mirror (thecorestandards.org) and the NGSS PDF. See `chat/curriculum/standards/SOURCES.md`.
