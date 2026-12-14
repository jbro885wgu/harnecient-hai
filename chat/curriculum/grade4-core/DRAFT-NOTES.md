# grade4-core: provenance, 2026-12-13 (claude)

Grade 4 of the school pilot: 8 courses x 3 units x 6 terms (144 terms). Grades 1 to 4 together teach 576 words, past the old 512 cap; HAI_TAUGHT_MAX is now 1024.

## Who made what
- **Lessons:** drafted by the free worker `cline` (one job per course, $0.00, about 1 to 2 minutes each, one at a time). The task text lists every earlier-grade term of the course as "do not use" and gives grade 4 topics.
- **Items, readings, finals:** made by `ops/hai_school_items` (a fixed rule) and judged by independent scripts: 608 items, 48 reading files, 0 failures.
- **Cases:** `hai_school_grade4core` 86/86, `hai_school_allfour` 106/106 (four grades in one 576-word ledger, a quiz and a talk check from each grade).
- **Talk check, all 96 units in one bank (measured after the last fix): 96/96 units pass, 3263 of 3264 items.** The run before the final two term replacements was 3262 of 3264 (see limits).

## Hand fixes (all of them)
- 15 terms repeated across the bank and were replaced; four of my first replacements collided again with words the worker had already used in the same course or earlier (so I checked a candidate list against the bank before the last picks); the worker's generic Music terms (lines, spaces, note) and Math zero were replaced because a plural of an earlier taught word would clash; PE beep was a sound, not a term.
- Full per-line log (copied from the working file, in order):
  - HAND FIX: LunchRecess/unit3: boundary -> sideline (duplicate term across the bank)
  - HAND FIX: Science/unit3: consumer -> predator (duplicate term across the bank)
  - HAND FIX: Science/unit3: producer -> decomposer (duplicate term across the bank)
  - HAND FIX: SocialStudies/unit3: court -> trial (duplicate term across the bank)
  - HAND FIX: LunchRecess/unit1: fruit -> snack (duplicate term across the bank)
  - HAND FIX: LunchRecess/unit3: game -> teammate (duplicate term across the bank)
  - HAND FIX: SocialStudies/unit2: legend -> compass rose (duplicate term across the bank)
  - HAND FIX: Science/unit1: pitch -> volume (duplicate term across the bank)
  - HAND FIX: LunchRecess/unit3: referee -> captain (duplicate term across the bank)
  - HAND FIX: PE/unit3: rule -> agility (duplicate term across the bank)
  - HAND FIX: PE/unit3: safety -> helmet (duplicate term across the bank)
  - HAND FIX: SocialStudies/unit2: scale -> map key (duplicate term across the bank)
  - HAND FIX: Art/unit1: shadow -> highlight (duplicate term across the bank)
  - HAND FIX: Music/unit1: stem -> bar line (duplicate term across the bank)
  - HAND FIX: Math/unit3: symmetry -> reflection (duplicate term across the bank)
  - HAND FIX: Science/unit1: volume -> echo (second pass: first replacement collided)
  - HAND FIX: Music/unit1: bar line -> double bar (second pass: first replacement collided)
  - HAND FIX: Art/unit1 line 7 highlight -> negative space (worker already had highlight; my first replacement duplicated it)
  - HAND FIX: PE/unit3 line 7 helmet -> mouthguard (same reason)
  - HAND FIX: Science/unit1 line 4 echo -> decibel (same reason; and volume was the worker's own)
  - HAND FIX: Art/unit1 line 7 negative space -> contour (worker already had negative space)
  - HAND FIX: Music/unit1: lines -> grand staff, spaces -> accidental, note -> time signature (worker terms were generic, and plurals of earlier taught words would clash)
  - HAND FIX: Math/unit2: zero -> hundredths (generic term)
  - HAND FIX: Music/unit1 time signature -> tempo (grade 2 has time signature)
  - HAND FIX: PE/unit2 beep -> pacer test (a sound, not a term)
  - HAND FIX: Music/unit1 tempo -> crescendo (grade 1 has tempo)
  - HAND FIX: Music/unit1 crescendo -> octave (grade 2 has crescendo; checked free first)
  - HAND FIX: LunchRecess/unit1 menu -> cafeteria (menu is a built-in hai command word, so asking about it gets the command help; recorded in book 28)
  - HAND FIX: LunchRecess/unit1 cafeteria -> utensil (cafeteria is in grade 1; my first fix duplicated it)

## Limits
- PE is again the weakest course (offense, jersey, lap, record); a teacher should replace several terms. Nobody has read the lessons or the 24 passages as a human.
- A term that is also a built-in hai command word cannot be asked about: "what is a menu" answered with the command help, because the built-in match is stronger than the taught word. The worker's LunchRecess term `menu` was replaced for that reason. Other built-in words may do the same (hi, help, account, nav, bye, quit, menu).
- Many meanings repeat the term, so a quiz is partly a lookup; the talk check asks through the real chat path.
- "what are rules" answers about the exact taught word "rules" (grade 1 has both) and counts as a miss; it is the right answer.
