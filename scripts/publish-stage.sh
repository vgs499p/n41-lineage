#!/usr/bin/env bash
# publish-stage.sh TAG FILE...: hands a stage's results on as a prerelease of this repository.
# Not as workflow artifacts: those share one small storage quota over the whole account.
set -euo pipefail
tag=$1; shift
gh release view "$tag" >/dev/null 2>&1 ||
  gh release create "$tag" --prerelease --target "$GITHUB_SHA" --title "$tag" --notes "Newest result of this stage"
{ echo "commit $GITHUB_SHA"; echo "run $GITHUB_RUN_ID"; } > "$RUNNER_TEMP/$tag.txt"
gh release upload "$tag" --clobber "$@" "$RUNNER_TEMP/$tag.txt"
