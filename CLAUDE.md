@AGENTS.md

C++ ABOVE EVERYTHING ELSE: write everything in C++. No new C, no Python, ever (none of our own is left; the only
`.py` files belong to third-party libraries). Another language only where C++ is really impossible or clearly not
practical (third-party libraries such as BearSSL, a few lines of assembly for the game's calling conventions, short
shell / PowerShell / CMake glue); if in doubt, ask the owner first (see AGENTS.md, "Language: C++ above everything else").

Claude Code: the hook in `.claude/settings.json` refuses any write or edit of a Python file here.
Do not work around it; write the change in C++ instead.

Keep ONLY the latest version of anything versioned (see AGENTS.md, "Versions"): never copy a folder to make a new
version, `git mv` the old one and change its files. Older versions live in git history only.

Keep it simple, but always legal (reimplement game code from a description, never rewrite it 1:1) and only
simplify when the result does 100% of what the original does; if a simpler way would break anything, don't (see
AGENTS.md, "Keep it simple, but legal and exact").

No copied or identically reproduced proprietary game code (CONTRIBUTING.md): write independent implementations of the
required behaviour; never copy Naughty Dog's, Bluepoint's or Sony's code, whole functions or large arrays of executable
bytes. Renaming variables, reformatting or mechanically translating decompiled code does not make a copy independent.
Only short instruction patterns that locate and verify patch sites in the player's own copy are allowed.

Port assets from the PS3 only when PS4 has none: if PS4 has the asset anywhere (campaign included, e.g.
baseball-shirt / red shirt Drake as a campaign skin), use PS4's, with its better textures and a smaller import
(see AGENTS.md, "Assets: PS4 first").

Always on, every session (see AGENTS.md, "Agent tools: context-mode and caveman lite, always on"):
- context-mode: run any step that counts, filters or searches more than about 20 lines (logs, build output,
  disassembly, big files) through the context-mode connector's `ctx_execute` and print only the answer.
- Caveman lite: replies are short and direct, in complete sentences, with every technical fact kept exact. Chat only:
  code, comments, commits, PRs and docs stay normal prose.

Helper source (`u3mp/helper-source/`), in short: a contributor syncs their fork, edits only that folder, and opens a
pull request; the maintainer merges it, and the merge builds the next helper version on GitHub by itself. So: never
make or rename a helper version, never touch the generated block at the end of `u3_lan_profiles.cpp`, write only
between the contributor markers, and port only the rows assigned to you (see AGENTS.md, "Helper source: several people
at once", and CONTRIBUTING.md, section 8).

Maintainer's agent: a merge to main that changes the helper's source starts the `Helper` workflow by itself, which
puts the new helper version's build folder on main (it opens and merges that pull request itself, with no token or
secret). After merging a helper change, follow that run without being asked; if it failed or left the `helper-v<new>`
branch or pull request unmerged, fix it and get the version onto main yourself. When the owner asks for a new helper,
run the workflow by hand on main. `tools/check_helper_built.sh` stops any release whose helper source changes are not
in a helper version (AGENTS.md, "A fix that needs a new helper").

## Portable code: Windows, Linux and macOS, x86-64 and arm64

Write code that can be compiled on Windows, Linux (all distributions) and macOS, on x86-64 and on arm64. Every fix
carries the code for all three systems in the same pull request, and the Windows, Linux and macOS builds must all pass.
No Windows-only (or Linux-only, or Mac-only) dependencies; an operating-system call stays behind one small platform
function. Details: "Portable code: Windows, Linux and macOS, x86-64 and arm64" in AGENTS.md.
