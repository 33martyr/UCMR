#!/usr/bin/env bash
# CI glue (.github/workflows/rerun-lost-runners.yml): re-runs the jobs of a finished build run that GitHub never gave a
# runner. GitHub's arm64 Macs are scarce: such a job waits 30-50 minutes and ends cancelled with "The job was not
# acquired by Runner of type hosted even after multiple attempts", which leaves an otherwise green pull request red.
# A run is re-run only when every failed or cancelled job is such a job, it is the newest run of its workflow for its
# branch (a re-run of an older one would cancel the newer one through the concurrency group), and it is below its eighth
# attempt. Needs GH_TOKEN (actions: write, checks: read), RUN_ID, RUN_ATTEMPT, WORKFLOW_ID, RUN_BRANCH, RUN_EVENT.
set -euo pipefail
repo=repos/$GITHUB_REPOSITORY
(( RUN_ATTEMPT < 8 )) || { echo "attempt $RUN_ATTEMPT: not re-run again"; exit 0; }
newest=$(gh api "$repo/actions/workflows/$WORKFLOW_ID/runs?branch=$RUN_BRANCH&event=$RUN_EVENT&per_page=1" \
    --jq '.workflow_runs[0].id')
[[ $newest == "$RUN_ID" ]] || { echo "run $newest is newer: not re-run"; exit 0; }
lost=0 other=0
while read -r id name; do
    [[ -n $id ]] || continue
    notes=$(gh api "$repo/check-runs/$id/annotations" --jq '.[].message' || true)
    if grep -q 'not acquired by Runner' <<< "$notes"; then
        echo "no runner: $name"; lost=$((lost + 1))
    else
        echo "failed or cancelled: $name"; other=$((other + 1))
    fi
done <<< "$(gh api "$repo/actions/runs/$RUN_ID/jobs?filter=latest&per_page=100" \
    --jq '.jobs[] | select(.conclusion == "failure" or .conclusion == "cancelled" or .conclusion == "timed_out") | "\(.id) \(.name)"')"
if (( lost == 0 || other > 0 )); then echo "nothing to re-run ($lost without a runner, $other other)"; exit 0; fi
echo "re-running the $lost job(s) no runner took"
gh api -X POST "$repo/actions/runs/$RUN_ID/rerun-failed-jobs" > /dev/null
