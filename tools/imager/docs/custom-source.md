# Build a specific Pectin revision

The default is **Local checkout**. It uses the Pectin files saved on your computer, including uncommitted edits. Skip this guide to build that code. Only the optional GitHub mode below selects a commit. Both modes require a compatible **macOS 26B131** profile.

## Desktop

1. Choose **App Options → Source → Edit**. Paste the link or a commit SHA. If you paste a repository URL you can also enter a branch or SHA in the second field.
2. Click **Check source**. This fetches and inspects the source without running its build scripts. Use **View commit** to inspect the actual code. Check the repository, the 40-character commit and its build scripts.
3. Only if you trust the revision, select the checkbox and choose **Use this commit**. A custom build can execute code with your account's permissions and access local files. The temporary directory provides no operating-system isolation.
4. Select the build type in **App Options**. Check the revision again on **Review**. The suggested filename includes `custom-` and the first 12 characters of the commit. Device selection, capacity checks and separate erase confirmation work as for a default build.
5. Choose **App Options → Source → Edit → Local checkout** to undo a selection. Starting a new build after completion restores the local checkout.


## Accepted sources

| Input | Selected revision |
| --- | --- |
| `623e4d1` or a full SHA | Commit in Cosmo/pectin |
| `https://github.com/OWNER/pectin` | Repository's default branch at preview time |
| Repository URL with the optional revision field | Specified branch or commit |
| `https://github.com/OWNER/pectin/tree/feature/name` | Branch named `feature/name` |
| `https://github.com/OWNER/pectin/commit/SHA` | Exact commit |
| `https://github.com/Cosmo/pectin/pull/NUMBER` | [Pull request head](https://docs.github.com/en/pull-requests/how-tos/review-pull-requests/checking-out-pull-requests-locally), before any merge into the base branch |
| `https://github.com/Cosmo/pectin/pull/NUMBER/commits/SHA` | That individual commit |

Use a public GitHub HTTPS URL. Private repositories, credentials, local directories, SSH URLs and arbitrary Git options are unsupported. Short hashes of 7–39 hex digits use the [GitHub commit API](https://docs.github.com/en/rest/commits/commits#get-a-commit). Use the full SHA if GitHub is unavailable or rate-limited. Resolving a moving GitHub branch requires a network connection.

## Command line

Inspect a source first. These commands do not run the selected project's build scripts.

~~~powershell
python -B pectin-imager source 623e4d1
python -B pectin-imager source https://github.com/Cosmo/pectin/pull/84
python -B pectin-imager source https://github.com/OWNER/pectin --ref feature/name
~~~

Use a reviewed full SHA for an automated build. This example selects an earlier revision with Metal resources compatible with the two-file updater.

~~~powershell
$sha = "3fe0705be7b96dc822ed074476ec808b1b0c9222"
$link = "https://github.com/Cosmo/pectin/commit/$sha"
python -B pectin-imager build-update --source $link --trust-commit $sha
python -B pectin-imager drives
python -B pectin-imager build-image --source $link --trust-commit $sha --disk DRIVE_ID
~~~

Replace `DRIVE_ID` with the identifier from `drives`. This only reads capacity. To build a PR, use its URL as `--source` and the full reviewed PR head as `--trust-commit`. The command stops if GitHub now reports another commit. Use the immutable commit URL to reproduce an earlier review. The guided terminal menu always uses the local checkout.

## Compatibility checks

- Custom Git caches are under `<workspace>/sources/custom/`, grouped by repository and exact SHA. A moving branch is resolved during preview. The GUI builds the reviewed snapshot even if the branch moves later. The original Pectin checkout stays untouched.
- The Git commit, tree and exported contents are checked again in a disposable directory. For custom revisions the initial export digest records what was fetched. It does not certify the author or quality of the code. The reviewed Apple profile and build manifest remain fixed.
- The worker adds its own helper files in the temporary build directory. If a path collides with a Pectin file, the job stops before compilation. Incompatible build interfaces may also cause the compiler to stop.
- These checks cannot guarantee a successful boot. Keep the [build log](../README.md#downloads-and-storage) with your custom artifacts. It records the source link, commit, tree and export SHA-256.
