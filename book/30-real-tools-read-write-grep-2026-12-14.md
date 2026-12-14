# 30. Real tools for hai: read, list, grep, write, replace (BUILT 2026-12-14, claude; owner: "yes real tools, including read / write file ... it will basically function like an agent long term")

hai can now act on real files through one sandboxed op. This chapter says what exists, the rules, the proofs that can fail, my mistakes, and what is NOT built. Design source: book 25 sections 3 to 5 (a tool call is verb + args, a permission check, a row; sandbox rules written before any verb); the standing `/act` rule ("hai only PROPOSES, never runs") still holds for commands: file tools are a different, much smaller power.

## 1. What exists
| Piece | Where | Does |
|---|---|---|
| the tool op | `ops/hai_tool.c` | `hai_tool <perms> <root> read / ls / grep / write / replace / check`. The ONE place the path and permission rules live. |
| the grammar | `tool_parse` in `ops/hai_chat_core.c` and `toolParse` in `docs/engine.js` | recognises a tool phrase in a chat line |
| the runner | `tool_runner` in `ops/hai_chat.c` only | fork + exec of `hai_tool` (no shell), 10 s limit, output cap, reads `chat/data/tools.pdl` |
| the hook | `hai_chat_set_tool_runner` in `hai_chat_core.h` | the core starts no process: with no runner every tool phrase answers "Tools are off here" (the school op, the web demo) |
| config | `chat/data/tools.pdl` (ROOT, BIN, PERMS; ships with no ROOT = off), `chat/data/tool_perms.pdl` (ALLOW rows) | inputs; nothing said in a chat can change them |

## 2. How to talk to it (the grammar; keywords case-insensitive, a leading `/` and "please" allowed)
- `read file P` / `read P` (P has a `.` or `/`) / `cat P` / `open P` / `show file P`
- `ls [P]` / `list files [in P]`
- `grep PATTERN [in P]` / `search for PATTERN [in P]` (quote the pattern to include spaces: `grep "two words" in docs`)
- `write file P with TEXT` / `create file P with TEXT` / `save file P with TEXT`: creates a NEW file only
- `replace file P with TEXT`: the old text is first copied to `P.hai-bak`
- "read a book", "write a poem", "show me the menu", "replace the word" are ordinary sentences, not tool phrases (cases prove it). A tool phrase also dismisses a pending "what does X mean?" question.
- A write or replace is only PROPOSED ("I would write 14 bytes to new file hello.txt. Say yes to do it, or anything else to cancel."): nothing changes until the next line is a yes (yes, y, yep, yeah, ok, okay, sure, confirm, do it). A new tool phrase cancels the pending write and runs. The proposal is a `TOOLPROP` ledger row, so it survives a restart.

## 3. The rules (each has a case that can fail)
1. **Sandbox:** one ROOT. `..`, absolute paths and a backslash are refused; the root and the target are resolved with `realpath` and the result must be under the root, so a symlink that leaves the root is refused (read, ls, write, replace); grep never follows a symlink. A path that would not fit a buffer is refused, never silently cut.
2. **Private names:** a path containing `xyzfs/users`, `.env`, `wallet`, `passphrase`, `id_rsa`, `id_ed25519`, `.pem`, `.key`, `secret`, `credential`, `providers.json`, `.ssh`, `api_key`, `apikey`, `.git/`, `password`, `.netrc`, `.npmrc`, `.pypirc`, `private_key` is refused (checked on the typed AND the resolved path); `ls` hides such names and says how many; `grep` skips them. A root that is shallow (fewer than two levels) or private is refused.
3. **Permissions:** a verb with no `ALLOW` row is refused; `DENY` beats `ALLOW`; no permissions file means every tool is off.
4. **Caps (can only be lowered):** read 32 KiB, write 16 KiB, grep 100 matches / 3000 files / 1 MiB per file / depth 8, ls 200 entries. Text only (a NUL byte near the start refuses read and skips grep).
5. **Privacy of the ledger:** what a read shows goes to the person, never into the ledger. A `TOOL|ts|verb|arg|status|bytes` row records the call; the SAID row says "(tool read X: N bytes shown; the output is not stored in the ledger)".
6. **No silent cuts, in any stage:** the tool says "[truncated: showed N of M bytes]", the runner and the engine each add "[output cut here ...]" if their buffer is smaller. (Found by a test: the runner's first buffer cut a 16 KB file silently at 3999 bytes.)
7. **The agent never grants itself a permission** (book 25 OPEN item, kept): config and permissions are files only a person edits.

## 4. Proof (RAN 2026-12-14)
- `hai_tool` 82/82: the escape cases come first (dotdot, absolute, symlink to a file and to a folder outside, write and replace through a symlink, backslash), each private-name case, then the tools, then permissions and caps. Every refusal has a paired control (a symlink that stays inside the root IS read), and the outside file is checked untouched.
- **Mutant proof:** with the containment test disabled (a build that compiles) the same case FAILS 8 assertions: it reads "OUTSIDE SECRET", overwrites the outside file and writes a file outside the root.
- `hai_chat_tools` 70/70: the same escapes THROUGH the chat; a write is only proposed and no file exists before the yes; a second yes writes nothing; anything else cancels; a new tool phrase cancels and runs; the ledger holds no file text, no outside secret, no private token; tools off without `tools.pdl`; a read-only permissions file refuses a write before it is proposed; a 16 KB file is cut with a note.
- **Mutant proof 2:** with "any line confirms a pending write" the cancel assertions FAIL (3), including the check that the old text was kept.
- `hai_web_parity_tools` 68/68: 33 phrases through both engines (tool phrases get "Tools are off" in both; ordinary sentences are not mistaken). All 46 hai cases pass, 2669 of 2669, each with exit code 0.

## 5. My mistakes this round (so the next agent does not repeat them)
- I ran a mutation with `perl -pi` (in place) on the REAL engine source instead of a copy; the mutant line ("any line confirms") sat in `ops/hai_chat_core.c` until the next full regression failed three assertions. **A mutant must be built from a copy made first; never `-i` on the real file.** Removed; no other copy of it exists (grep clean).
- A first mutant did not compile (unused variable under `-Werror`), so its 59 failures were the wrong reason; rebuilt so only the targeted check was off.
- My hand value was wrong once (a 32-byte file counted as 33); checked with `wc -c`.
- A regression run printed "Terminated" and one case showed 1/1; I only trusted the totals after recording each case's exit code and rerunning it alone.

## 6. Limits, stated plainly
- FIXED 2026-12-14 (later): tool phrases are parsed from the UNTRUNCATED line, so a write can carry up to 1500 characters of text (a 719 byte write is a case) although the chat's own line limit stays 200 (the TURN row logs the first 200 characters); quoted paths work for every verb (`read file "my notes.txt"`, `write file "a b.txt" with hi`). Still true: an UNQUOTED path with a space is not a tool phrase (it is an ordinary sentence), and `open google.com` looks like a path.
- The text a person asks hai to WRITE is stored in the `TOOLPROP` row (it must survive a restart); only what a READ shows is kept out of the ledger.
- A race between the check and the open is narrowed (`O_NOFOLLOW` on the resolved path), not removed.
- One tool call per turn; no plan, no loop, no patch/edit-in-place, no append, no run-a-command tool (a command tool stays behind the `/act` propose-only rule until the owner decides otherwise), no tool results fed back into hai's own reasoning. The grammar is C code and a JS mirror, not data rows yet (house rule D92 wants data; stopgap, removal condition: a `tools.pdl` row per verb with its phrase patterns).
- The web demo has none of this (a browser has no folder); it only recognises the phrases so both engines answer alike.
- Nobody has used it in the real window yet; no human has tried the replies.

## 7. Toward an agent (not built; in this order)
1. (done) long write text and quoted paths.
2. Multi-step: a goal row, a plan of tool calls proposed as a list and confirmed once, each step a TOOL row (the harness verdict is the loss; a held-out goal set per the meta strategy).
3. A `patch` verb (replace a unique string in a file) so edits are small and reviewable, with the same `.hai-bak`.
4. Permission growth by trust (book 25 section 4: `ALLOW verb once trust >= 0.80`), set by the person, shown in the WHY line.
5. A command tool only through the `/act` allow-list and a human yes, and only after 1 to 4 have real use behind them.

## 8. Found by using it on the real repo (2026-12-14, after the first commit)
I pointed the tool (read-only permissions) at this very repo and asked it things an agent would: `ls cases`, `grep HAI_TAUGHT_MAX in ops`, `read file chat/data/tools.pdl` all worked on real code; a write was refused by the read-only file. **It also read `.git/config`**, which can hold a remote URL with a credential in it: the deny list had no `.git`. Fixed the same day: `.git/` (a bare `.git` matches too, because the check appends a slash), `password`, `.netrc`, `.npmrc`, `.pypirc`, `private_key`; nine new assertions (`hai_tool` 82/82) with controls that `.gitignore` and `.github/` stay readable. Lesson: a deny list written from imagination has holes; read a real repo through the tool before trusting it. Still true: the list covers NAMES, not content: `grep wallet` found book text that merely mentions the word, and a secret pasted inside an ordinary file would be shown. A person should choose the ROOT with that in mind.

## 9. Multi-step plans (2026-12-14)
**What.** A plan is a NAME for a chain of 1 to 8 tool phrases joined by `then`, kept in the person's own ledger as a `PLANDEF` row (up to 32; `PLANDEL` forgets one). Phrases: `plan NAME: STEP then STEP`, `define plan NAME as ...`, `plans`, `show plan NAME`, `run plan NAME [with A B C]`, `forget plan NAME`. Example: `plan scan: grep TODO then write file todos.txt with ${last}`.
**Rules (each one has a case that fails without it).**
1. Every step must be a tool phrase at SAVE time; a bad plan is refused with the step number.
2. Steps run in order and STOP at the first refusal or error; the reply says how many already ran (no undo: a write that ran stays, and `replace` keeps its `.hai-bak`).
3. A plan with a write or replace step is shown whole and confirmed ONCE (`yes` runs all N). A read-only plan runs without asking. A pending plan is cancelled by any other line.
4. `${last}` (the step before) and `${1}` `${2}` `${3}` (the words after `with`) may be only the TEXT of a write or replace, or a grep pattern, NEVER a path, and `${last}` never in step 1. This is the injection rule: text read from a file can be written somewhere the plan names, but cannot choose where, and cannot become a command (case: a file holding "write file evil.txt with x" is copied as text, evil.txt does not exist). A mutant that allowed a placeholder path failed 2 cases.
5. A plan never runs another plan and has no loop or branch (so it always ends: at most 8 tool calls).
6. Every step still goes through the sandbox and the permissions file: a plan saved under read-only permissions refuses its write step at run time (case). The ledger gets one TOOL row per step and a PLANRUN row (name, ok or stopped, steps done of N); what a step showed is not stored.
**Starter pack.** `chat/data/packs/plans.pdl` (8 plans for a software project: show-readme, list-src, find-word-save, show-util, list-tests, copy-todo, search-guide, backup-main), loaded with `/pack plans` in the hai front end. DRAFTED BY THE FREE WORKER (cline, one job, about 2 minutes, $0): the supervisor wrote the task text and a judge that RUNS every drafted plan through the real chat on a fixture project (names, counts, saved, ran with no stop); it passed first time; every line read; the supervisor added the loader's plan-name check (hyphens) after the pack first loaded 0 rows, and wrote the engine and cases (engine C stays with the supervisor by house rule).
**Cases.** `hai_chat_plans` 63/63 (hand values, controls, injection, sandbox, read-only, forget, the pack on a fixture project), `hai_web_parity_tools` 88/88 (the browser engine recognises plan phrases and says tools are off, same bytes as C).
**Not done.** A plan cannot take a quoted path argument, cannot branch or repeat, and a stopped plan is not resumed; a plan's output is the last read step's text (cut at 2000 characters); the pack was drafted against one fixture layout, so on another project its paths simply refuse (the honest stop). The gated command tool is still the last item in section 7.
