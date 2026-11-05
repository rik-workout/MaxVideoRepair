# Releasing

[На русском](RELEASING.ru.md)

## The first publication

Once, before anything else:

1. Turn on two-factor authentication on GitHub. SignPath requires it.
2. Commit with GitHub's private address, so that your email stays out of the public history: the address looks like
   `<id>+<login>@users.noreply.github.com`, where `gh api user --jq .id` gives the id.
3. Create the public repository and push.
4. Turn on private vulnerability reporting, which `SECURITY.md` links to:
   `gh api -X PUT repos/<owner>/<repo>/private-vulnerability-reporting`.
5. Add a description and topics to the repository, so that people searching for this kind of repair can find it.
6. Publish the first release (below). Until then the Updates button says that no releases exist.

## A new version

1. Change the version in `src/version.h` and `CITATION.cff`, and add a section to `CHANGELOG.md`.
2. Commit, then push a tag with the same version: `git tag v1.2.3 && git push origin main v1.2.3`.
3. GitHub Actions builds everything from source and creates a **draft** release with the archive, the FFmpeg source
   and `SHA256SUMS.txt`. A tag that differs from `src/version.h` stops the build.
4. If signing is set up, approve the signing request in SignPath.
5. Read the draft, then press **Publish**. Only now do people get it through the Updates button.

Do not edit or replace the archive by hand after it is published: the update checks it against `SHA256SUMS.txt`.

## What users see

The Updates button reads `releases/latest` and looks for two files of the release: `MaxVideoRepair-<version>-win64.zip` and
`SHA256SUMS.txt`. Drafts and pre-releases are not offered.

## Setting up SignPath

The certificate comes from SignPath Foundation, so signed files show **SignPath Foundation** as the publisher. Your name
stays in the file properties, the About window and the license.

Conditions that matter here, from the [SignPath terms](https://signpath.org/terms):

- the project has to be released already in the form that gets signed, so publish an unsigned release first;
- multi-factor authentication on GitHub and on SignPath;
- binaries are built from source in a verifiable way, and each release is approved by hand;
- only your own code gets signed: `ffmpeg.exe` stays unsigned inside the archive, which the terms allow.

Steps:

1. [Apply](https://signpath.org/apply) with the repository address. Mention that `ffmpeg.exe` is included unsigned, and
   ask whether it can be signed as well, because it matters for Smart App Control (see below).
2. In the SignPath project, connect GitHub as the trusted build system, and paste `.signpath/artifact-configuration.xml`
   as the artifact configuration.
3. In the GitHub repository settings, add the secret `SIGNPATH_API_TOKEN` and the variables `SIGNPATH_ORGANIZATION_ID`,
   `SIGNPATH_PROJECT_SLUG` and `SIGNPATH_SIGNING_POLICY_SLUG`. The release workflow starts signing once they exist.
4. Change the **Code signing policy** section of the README to the required wording:
   *Free code signing provided by [SignPath.io](https://about.signpath.io), certificate by [SignPath Foundation](https://signpath.org)*.

The signing step waits up to about 5.5 hours for the approval. If it times out, run the workflow again from the tag.

## After signing: reputation

A signature does not remove every warning at once. SmartScreen builds its reputation from downloads. If a new version
is flagged wrongly, submit it at the [Microsoft file submission page](https://www.microsoft.com/en-us/wdsi/filesubmission)
as a software developer.

## Other ways to reach users without warnings

- **Microsoft Store:** registration is free for individual developers, and the Store signs MSIX packages, including
  every program inside them. That would also cover `ffmpeg.exe`. It requires a separate package, with the update button
  turned off, because the Store delivers updates itself.
- **Azure Artifact Signing:** about 10 USD a month, but at the time of writing individuals are accepted only from the
  USA and Canada.
- **A commercial certificate:** roughly 150–300 USD a year.
