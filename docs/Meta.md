# Meta

This page holds every rule about how the documentation is written and kept.

- Every page MUST live under `docs/` and MUST have a PascalCase name.
- A page MUST stay below 150 lines and 8 KiB.
- A sentence MUST have at most 25 words.
- A page about the code MUST name the file or the test that proves each claim.
- The blocks between the generated markers MUST come from `cakeunbake spec` and never from an editor.
- A change that makes a page wrong MUST fix the page in the same commit.

The workflow `.github/workflows/wiki-sync.yml` mirrors this folder to the GitHub Wiki after each push to main. An edit in the wiki itself is lost at the next push.
