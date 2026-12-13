# RC4 and VisPy2/GSP preview release intent

Updated: 2026-12-14. This records the maintainer's agreed direction. RC3 is published; RC4 is in preparation. No RC4 candidate, source revision, final feature scope or publication action has been selected or approved by this document.

## Target and sequence

Aim for a public milestone during the week of 14–20 December 2026: Datoviz RC4, followed by compatible GSP and VisPy2 developer previews, their websites and a focused announcement. The date is a target, subject to validation. A stable release of the entire stack and complete Matplotlib gallery coverage are outside this milestone.

1. Continue the authorized gallery feature work and independent architecture reviews. Prepare documentation, website and outreach drafts in parallel where ownership and worker capacity allow.
2. Make an explicit maintainer decision on RC4 scope and the exact candidate. Record included changes, deferred work, source revisions and known limitations before freezing.
3. Validate that candidate under the existing Datoviz release process, fix candidate defects, and prepare the exact RC4 artifacts and publication evidence.
4. Prepare GSP and VisPy2 previews against that exact Datoviz runtime. Their package set, documentation, examples and advertised capabilities must agree.
5. Finalize the websites, showcase, measured performance claims and announcement around the accepted artifacts. Publish only after the required approval of the exact content and actions.

After the freeze, candidate work focuses on fixes and required validation. Further feature expansion continues separately. A feature found after the freeze does not enter RC4 automatically; any scope change needs a recorded decision and fresh affected evidence.

## Scope of the previews

The main story is running supported Matplotlib plots on the GPU with two additional lines. The native VisPy2 API provides a separate route for interactive large-data 2D and 3D visualization. Preserve the existing VisPy site and make clear that mature VisPy remains available. Present GSP and direct Datoviz use as advanced paths. Describe the browser backend as experimental and limited to its verified capabilities.

The previews need a tested installation path, Matplotlib-backend and native-API quickstarts, a curated reviewed gallery, an accurate support matrix and clear known limitations. APIs may change during the preview. Neither a particular gallery percentage nor API stability is a release promise.

Measure a small representative performance set before making speed claims. Keep data size, hardware, runtime, warm-up, rendering and interaction measurements explicit. Full per-example and category benchmarking can follow; draft charts must not be presented as measured results.

## Acceptance and evidence

| Deliverable | Required evidence before claiming it is ready |
| --- | --- |
| Datoviz RC4 | The existing RC4 required gates, exact source and artifact identities, package and platform checks, documentation and known-limitations review. Existing policy governs any explicit exception. |
| GSP/VisPy2 preview | A pinned compatible package set, clean-environment installation and startup, declared Python/platform support, capability negotiation and honest failures on unavailable features. Development-source success alone is insufficient. |
| Curated examples | Exact candidate output, source and data provenance, interaction checks where advertised, independent review and no silent raster fallback. Technical support and human visual approval remain distinct. |
| Websites | Installation and examples matching shipped packages; working navigation, links and desktop/mobile presentation; public content separated from private review and desktop-launch functions. Preserve legacy VisPy and the existing Datoviz site unless an exact change is approved. |
| Outreach | One clear preview announcement, a short showcase and only verified claims. Review exact drafts and assets before publication or sending messages. |

Maintain one candidate manifest with the Datoviz, GSP and VisPy2 source revisions, package versions, artifact hashes, environment and platform matrix, test receipts, gallery counts and known gaps. Add website revisions and media/benchmark provenance before publication. Update it when any candidate input changes.

## Decisions still open

- The RC4 freeze date, exact source revision and final included feature set.
- Which pending RC4 requirements are closed, deferred where policy permits, or need further work. This intent does not waive existing gates.
- GSP and VisPy2 preview versions, supported platforms/Python versions and installation commands.
- The reviewed showcase selection, release-specific gallery counts and benchmark claims.
- Final public website paths, exact deployed content, announcement text, media and publication timing.

## Ownership and next checkpoint

Keep one feature integration owner, independent architecture and implementation review, and scoped workers with separate writes. Release integration must verify the combined package set rather than assembling unrelated passing results. Website and outreach drafts can advance in parallel, but their public claims follow the accepted runtime.

The next checkpoint is a maintainer decision on a proposed RC4 scope and freeze candidate after the current implementation results and remaining release gates are summarized. Overnight feature work remains authorized and unattended; this future release decision does not add a human approval dependency to that work.

## Related records

- [Release sequencing and publication policy](RELEASE.md).
- [Required RC4 and final work](RC4_PLAN.md).
- [Current release status](STATUS.md).
- [Distribution and release checklist](DISTRIBUTION_RELEASE_CHECKLIST.md).
- [Documentation acceptance and outreach queue](DOCUMENTATION.md).

