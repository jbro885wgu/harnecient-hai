# Grade-1 standard codes used to map the pilot terms

Codes only, kept in-house so mapping can be checked by script. The wording of each standard is NOT copied here; read the official page for the exact text.

- reading.codes: Common Core ELA grade 1, Reading Foundational Skills (RF), Language (L), Reading Informational (RI) and Reading Literature (RL). Official pages: https://www.thecorestandards.org/ELA-Literacy/RF/1/ , https://www.thecorestandards.org/ELA-Literacy/L/1/ , https://www.thecorestandards.org/ELA-Literacy/RI/1/ , https://www.thecorestandards.org/ELA-Literacy/RL/1/ . RL.1.8 is left out (not applicable to literature). L.1.3 is left out (no grade 1 content).
- math.codes: Common Core Mathematics grade 1 domain pages: https://www.thecorestandards.org/Math/Content/1/OA/ , .../1/NBT/ , .../1/MD/ , .../1/G/ . Sub-standards (for example 1.NBT.B.2.a) are not listed; use the domain code.
- science.codes: NGSS grade 1 performance expectations (1-PS4-1 to 1-PS4-4, 1-LS1-1, 1-LS1-2, 1-LS3-1, 1-ESS1-1, 1-ESS1-2) and the K-2 engineering practice codes (K-2-ETS2-1 to 3). Extracted from the First Grade NGSS document of the Teaching and Learning office (Fall 2016) by pdftotext; NGSS text is the NGSS Lead States' work.
- Social studies, art, music, PE and lunch/recess: NO code set here. Their terms are marked NONE, not mapped to an invented code.

Not verified: a code-to-term mapping is a judgment. The script checks that every code exists in these lists; it does not check that the match is right.

## Update 2026-12-11: what was checked, and two corrections

- **Science codes are now checked against the NGSS grade-1 document** (`https://www.nextgenscience.org/sites/default/files/1%20Combined%20topicsf.pdf`, read locally with pdftotext). It holds all nine grade-1 PE codes and the engineering codes **K-2-ETS1-1, K-2-ETS1-2, K-2-ETS1-3**. **Correction:** `science.codes` previously listed K-2-ETS2-1..3, which do not exist in this document; they are now K-2-ETS1-1..3.
- **Math and reading titles** (`titles.tsv`) come from `thecorestandards.org`. That site says it is an unofficial resource, not affiliated with NGA or CCSSO, and its statements are model-extracted excerpts. Check the exact wording against the official text before any claim.
- **Mapping:** one row per term in each course folder (`chat/curriculum/grade1-core/<Course>/standards.tsv`). Math, Reading and Science terms were mapped by a cline job per subject, then judged by a script and read line by line. The other five subjects are NONE: no code set exists for them here.
- **Result:** Math 17 of 18 terms mapped (1 NONE: weight); Reading 11 of 18 (7 NONE); Science 4 of 18 (14 NONE: force, motion, weather and the like have no grade-1 code in this list). The science gap is real, not a bug.
- The mapping is a judgment. The script checks only that each code exists in the subject's list and that the term order matches the lesson.
