#!/usr/bin/env bash
# CI glue: waits for another job of the same workflow run, so a job can do its own setup while that job still builds
# (GitHub's `needs:` holds back a whole job, not one step).
#   ci_wait_job.sh <job name> <artifact>   returns once that job's current attempt has uploaded the artifact; fails
#                                          when the job ends without it
#   ci_wait_job.sh <job name>              returns once the job has finished; fails unless it succeeded
# Needs GH_TOKEN (the run's token with `actions: read`); gives up after CI_WAIT_MINUTES (default 120).
set -uo pipefail
job=${1:?job name} artifact=${2:-}
api=repos/$GITHUB_REPOSITORY/actions/runs/$GITHUB_RUN_ID
start=$(date +%s)
deadline=$(( start + ${CI_WAIT_MINUTES:-120} * 60 ))
# the job's latest attempt as "status conclusion started_at" (started_at: null while it waits for a runner)
job_state() {
    gh api "$api/jobs?filter=latest&per_page=100" \
        --jq ".jobs[] | select(.name == \"$job\") | \"\(.status) \(.conclusion) \(.started_at)\"" 2>/dev/null | head -1
}
# the artifact, uploaded since the job's attempt started (a re-run job uploads it again; the older one does not count)
have_artifact() {
    local n
    n=$(gh api "$api/artifacts?name=$artifact&per_page=100" \
        --jq "[.artifacts[] | select(.expired | not) | select(.created_at >= \"$1\")] | length" 2>/dev/null)
    [[ ${n:-0} -gt 0 ]]
}
seen=0
while :; do
    read -r status conclusion started <<< "$(job_state)"
    if [[ -n ${status:-} ]]; then
        seen=1
        if [[ -n $artifact ]] && have_artifact "$started"; then echo "$job: $artifact is ready"; exit 0; fi
        if [[ $status == completed ]]; then
            if [[ -z $artifact ]]; then
                [[ $conclusion == success ]] && { echo "$job: success"; exit 0; }
                echo "::error::the job '$job' ended: $conclusion"; exit 1
            fi
            have_artifact "$started" && { echo "$job: $artifact is ready"; exit 0; }
            echo "::error::the job '$job' ended ($conclusion) without $artifact"; exit 1
        fi
    elif (( ! seen && $(date +%s) - start > 300 )); then   # a job of this run is listed from its start
        echo "::error::no job '$job' in this run"; exit 1
    fi
    (( $(date +%s) < deadline )) || { echo "::error::gave up waiting for the job '$job'"; exit 1; }
    sleep 20
done
