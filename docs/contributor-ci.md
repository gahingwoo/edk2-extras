# The contributor check

The same check for pull requests in every repository. It is one job of at
most 10 minutes, in `.github/workflows/contributor-check.yml`, and the other
repositories call it.

## What a contributor sees

| | Runs | Fails the pull request |
| --- | --- | --- |
| `contributor / check` | always, at once | yes |
| documents only | the "always" commands, seconds | yes |
| sign-off, style, licence lines, links | with the check | no, a remark |
| builds of what changed (driver package) | when those paths changed | not required |
| `full test` | when a maintainer sets the label `full-test` | not required |

When it fails, the summary of the run says where to look and how to run the
same thing at home.

## Use it

```yaml
name: contributor
on:
  pull_request:
  push:
    branches-ignore: [main]
permissions:
  contents: read
concurrency:
  group: contributor-${{ github.ref }}
  cancel-in-progress: true
jobs:
  contributor:
    uses: gahingwoo/edk2-extras/.github/workflows/contributor-check.yml@main
    with:
      always: |          # seconds, documents too
        python3 tools/check-docs
      code: |            # only when more than documents changed
        make test
      run-it-yourself: |
        make test
```

`hints` holds commands, one per line, that only remark. `node: '22'` sets up
Node.js and runs `npm ci`. `areas` holds lines like `drivers ^drivers/`; a
further job can then start for that part only:

```yaml
  driver-build:
    needs: contributor
    if: contains(needs.contributor.outputs.areas, ' drivers ')
    runs-on: windows-2022
    timeout-minutes: 15
```

The commands see `$BASE` (where the change starts) and `$HEAD_COMMIT`.

## Rules

- The only required check is `contributor / check`. Never require a workflow
  that has a path filter: skipped, it stays "expected" and blocks the merge.
- `pull_request`, never `pull_request_target`. No secret is needed.
- Every job has `timeout-minutes`, every workflow a `concurrency` group. Runs
  of `main`, release branches and tags are never cancelled.
- Judge the change, not the repository: a fault that `main` already has must
  not fail a pull request.
- A message says what to do next. No comments by a bot.
- Heavy tests: on `main`, at night, or with the label `full-test`.
