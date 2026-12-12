# Hestia Repository Guidelines

These guidelines apply throughout the repository. Keep project-wide design details in `Docs/` instead of duplicating shared working policies here.
Use Japanese for user-facing responses, questions, and Q&A. Keep the design documents in `Docs/` primarily in Japanese.

## Design References

- Read [Architecture](Docs/Architecture.md) for the overall structure, [DesignPrinciples](Docs/DesignPrinciples.md) for core design principles and decision criteria, [DesignSources](Docs/DesignSources.md) for source provenance, and [OpenDecisions](Docs/OpenDecisions.md) for unresolved decisions.
- Use `Reference/` as research material when refining a design. Before implementing an adopted design, write or update its canonical document under `Docs/Design/`, adapting it to the repository's current types, APIs, and structure.
- Make the design document self-contained within `Docs/`. Incorporate the adopted material into the document and use `Docs/` links for related contracts. Keep references to `Reference/` in [DesignSources](Docs/DesignSources.md) for provenance when needed.
- Treat alternatives and supplemental drafts as proposals. If the canonical design and implementation differ, identify the difference and rationale before changing code.

## Coding Standard

- Before creating, modifying, or reviewing code, ensure the relevant rules from [CodingStandard](Docs/CodingStandard.md) and [CodingExamples](Docs/CodingExamples.md) are available in the current context and apply them. Read the documents if needed; otherwise, do not reread unchanged content.
- The include-path policy is undecided. Until it is settled, follow the existing style in each project.

## Implementation Rules

- Place Engine-internal types and types shared across the DLL boundary in `Hestia`; place Game Script-facing facades in `HestiaGame`.
- Make responsibilities, ownership, non-owning references, and destruction order clear. Expose only the operations callers need through public APIs and DLL boundaries.
- Separate functions and distinct groups of work with blank lines. Within a function, place a short Japanese comment before each meaningful stage to state its purpose. Explain the intent behind important ordering constraints, state changes, and failure handling where they occur.
- Follow the repository-root `.editorconfig` for line endings, indentation, and encoding.

## Implementation Workflow

- As part of ordinary task preparation, inspect the prompt and relevant design, then decide which steps and delegation are useful.
- Use the repository skill [hestia-implementation-flow](.agents/skills/hestia-implementation-flow/SKILL.md) when contract definition or delegated research/editing would help. If substantial work is expected, present the scope, proposed split, and model approach, then ask once before using the skill.
- The skill and Task/Report files are optional for small direct changes.
- Define the public API and the contract callers need first. Choose verification and TDD based on the change and its risk; do not require extra tests for every simple getter.
- Before finishing an implementation change, reread the affected function bodies and check whether a reader can follow the stages and understand the reasons for key decisions. Judge the comments by what they explain. Do not count comment lines, enforce a comment-to-code ratio, or add filler to meet a quota.
- For work selected for TDD, use RED → implementation → GREEN against public behavior and contract. For C++ tests, use `cpp-automated-testing` and the relevant `cpp-test-*` skills.
- When reviewing `Test/RunTests.ps1` results, first read the run folder's `Summary.md`. If there are zero failures, stop there. Otherwise, read `Failures.md` in the same folder and investigate the cited files and lines. Read XML or individual logs only if `Failures.md` is missing or insufficient.

## Changes and Verification

- Check Git status before work and preserve unrelated changes.
- Do not inspect or modify trailing whitespace; leave it to editor settings.
- For documentation changes, use [VerifyDocs](Tools/Verify/VerifyDocs.cmd) to check links and conflict markers in the target scope. See the [usage guide](Tools/Verify/README.md) for arguments and scope.
- For ordinary implementation checks, use [VerifyProject](Tools/Verify/VerifyProject.cmd) to build the target project's `Editor|x64` configuration. MSBuild builds its declared project dependencies. Use [BuildSolution](Tools/Verify/BuildSolution.cmd) for the three x64 runtime configurations when the task covers them or configuration-specific behavior needs verification.
- Run build and test commands (`VerifyProject`, `BuildSolution`, `RunTests`, and direct MSBuild invocations) outside the sandbox using command-scoped escalation and approval. See [BuildTroubleshooting](Docs/BuildTroubleshooting.md) for suspected environment-related causes and remedies.
- At completion, distinguish behavior that was verified from behavior and scope that remain unverified.

## Commit Messages

- Use `[English summary]Japanese comment`. Start the English summary with a work-type verb such as `Add`, `Update`, or `Refactor`, then briefly describe the change in Japanese (for example, `[Update]ビルド構成を追加`).
