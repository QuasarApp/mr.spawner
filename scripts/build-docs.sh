#!/usr/bin/env bash
#
# Copyright (C) 2020-2027 QuasarApp.
# Distributed under the GPLv3 software license, see the accompanying
# Everyone is permitted to copy and distribute verbatim copies
# of this license document, but changing it is not allowed.
#
# The build of the documentation site of the project (issue #63).
#
# The script replaces the Doxygen-only documentation page of the project with
# the full Material-style documentation site (the MkDocs Material theme of the
# mkdocs.yml configuration of the repository root):
#
#   1. the documentation sources are staged into build/docs-src (the
#      documentation/ and the examples/ directories of the repository keep
#      their layout inside the staged tree, so the relative links of the
#      documents - the links to the example files, for example - resolve
#      inside the site),
#   2. the directory links of the documentation get a page of their own (the
#      plugins directory of the staged tree carries a generated index page and
#      the directory links of the documents are rewritten to it: MkDocs does
#      not resolve links to directories),
#   3. the Doxygen API reference of the project is generated (the same
#      configuration substitutions as the Deploy Documentation workflow, with
#      the OUTPUT_DIRECTORY rewritten to build/doxygen-api),
#   4. the Material-style site is built from the staged sources (mkdocs.yml:
#      the sidebar navigation, the search, the responsive layout and the
#      light/dark theme of every documentation page),
#   5. the Doxygen API reference is embedded into the api/ directory of the
#      site (the target of the Read API button of the site header),
#   6. the root of the site carries a redirect page to the documentation home
#      (the MkDocs homepage is a nested document) and the 404 page of the site
#      redirects the legacy Doxygen URLs of the GitHub Pages deployment (the
#      pages of the old Doxygen-only site that the gh-pages branch carried) to
#      the new site,
#   7. the fast install and uninstall scripts of the project (issue #78) are
#      published in the root of the site (the GitHub Pages deployment serves
#      them verbatim, so the agent is installed with
#      "curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh" and
#      the install is removed with the uninstall script of the site),
#   8. the outcome of the build is verified (the site pages, the embedded API
#      reference, the search index, the install / uninstall scripts and the
#      Download / Read API buttons of the built pages).
#
# The Deploy Documentation workflow (.github/workflows/deploy-docs.yml) runs
# this script and deploys build/docs-site to the gh-pages branch.
#
# Usage:
#   scripts/build-docs.sh
#
# Environment:
#   MKDOCS             the mkdocs command of the build (default:
#                      "python3 -m mkdocs"; the CI installs the pinned
#                      mkdocs-material version with pip),
#   MRSPAWNER_DOCS_URL the URL of the deployed site (default:
#                      https://quasarapp.github.io/mr.spawner/), the target
#                      of the legacy Doxygen URL redirect of the 404 page.
set -euo pipefail

# The script runs from the repository root: the INPUT paths of the Doxygen
# configuration are CWD-relative and the script reads the repository files
# (doxygen.conf.in, mkdocs.yml, documentation/, examples/).
if [ ! -f doxygen.conf.in ] || [ ! -f mkdocs.yml ]; then
    echo "error: run scripts/build-docs.sh from the repository root" \
         "(doxygen.conf.in and mkdocs.yml are not in the current directory)" >&2
    exit 1
fi

MKDOCS="${MKDOCS:-python3 -m mkdocs}"
SITE_URL="${MRSPAWNER_DOCS_URL:-https://quasarapp.github.io/mr.spawner/}"

# The project version of the site (the 0.<commit-count>.<short-sha> scheme of
# the root CMakeLists.txt, the version of the Doxygen configuration): the full
# git history is required for the commit count.
PROJECT_VERSION="0.$(git rev-list --count HEAD).$(git rev-parse --short HEAD)"

SRC_DIR="build/docs-src"
API_DIR="build/doxygen-api"
SITE_DIR="build/docs-site"

echo "==> Building the Mr.Spawner documentation site (version ${PROJECT_VERSION})"

# 1. The staged documentation sources: the documentation/ and the examples/
#    directories of the repository, in their repository layout.
rm -rf "${SRC_DIR}"
mkdir -p "${SRC_DIR}"
cp -r documentation "${SRC_DIR}/"
cp -r examples "${SRC_DIR}/"
echo "==> Staged the documentation sources into ${SRC_DIR}"

# 2. The directory links of the documentation: the [plugins](plugins/) link of
#    the usage document and the [../documentation/plugins/] link of the
#    examples index point to a directory, and MkDocs does not resolve links to
#    directories (it leaves them as they are, so they would 404 on the site).
#    The build generates an index page of the plugins directory of the staged
#    tree (the list of the plugin documentation pages) and rewrites the
#    directory links of the staged documents to it, so every link of the site
#    resolves to a real page of the site.
PLUGINS_INDEX="${SRC_DIR}/documentation/plugins/index.md"
{
    echo "# The plugins of Mr.Spawner"
    echo
    echo "The documentation of every plugin of the project (with every use case"
    echo "of the plugin, every setting of it and the test that verifies it):"
    echo
    for pluginDoc in "${SRC_DIR}"/documentation/plugins/*.md; do
        pluginName="$(basename "${pluginDoc}" .md)"
        if [ "${pluginName}" = "index" ]; then
            continue
        fi

        echo "- [${pluginName}](${pluginName}.md)"
    done
    echo
    echo "The usage of the agent is documented in the [usage document](../usage.md)."
} > "${PLUGINS_INDEX}"
sed -i "s|](plugins/)|](plugins/index.md)|" "${SRC_DIR}/documentation/usage.md"
sed -i "s|](../documentation/plugins/)|](../documentation/plugins/index.md)|" \
    "${SRC_DIR}/examples/README.md"
echo "==> Generated the plugins directory index of the staged sources"

# 3. The Doxygen API reference of the project: the configuration substitutions
#    of the Deploy Documentation workflow (the repository has no
#    res/Logo_Web_alpha.png, the referenced DoxygenLayout.xml and the
#    referenced Doxygen style sheet do not exist in the submodule either, so
#    all three are cleared to avoid broken references and warnings in the docs)
#    with the OUTPUT DIRECTORY rewritten to the API directory of the build (the
#    Doxygen output of the site is the api/ directory of the site, not the
#    docs/ directory of the repository; doxygen has no command line
#    configuration override, so the value is rewritten in the generated
#    configuration).
sed -e "s|@MRSPAWNER_VERSION@|${PROJECT_VERSION}|" \
    -e "s|^PROJECT_LOGO           = .*|PROJECT_LOGO           =|" \
    -e "s|^LAYOUT_FILE            = .*|LAYOUT_FILE            =|" \
    -e "s|^HTML_EXTRA_STYLESHEET[[:space:]]*=.*|HTML_EXTRA_STYLESHEET  =|" \
    -e "s|^OUTPUT_DIRECTORY[[:space:]]*=.*|OUTPUT_DIRECTORY       = ${API_DIR}|" \
    doxygen.conf.in > doxygen.conf
doxygen doxygen.conf
if [ ! -f "${API_DIR}/index.html" ]; then
    echo "error: the Doxygen API reference was not generated (${API_DIR}/index.html missing)" >&2
    exit 1
fi
echo "==> Generated the Doxygen API reference into ${API_DIR}"

# 4. The Material-style documentation site from the staged sources: the
#    sidebar navigation, the search, the responsive layout and the light/dark
#    theme of every documentation page of the repository.
rm -rf "${SITE_DIR}"
${MKDOCS} build -f mkdocs.yml -d "${SITE_DIR}"
if [ ! -f "${SITE_DIR}/documentation/index.html" ]; then
    echo "error: the documentation site was not built (${SITE_DIR}/documentation/index.html missing)" >&2
    exit 1
fi
echo "==> Built the documentation site into ${SITE_DIR}"

# 5. The Doxygen API reference embedded in the site: the target of the Read
#    API button of the site header (the extra.api_url of mkdocs.yml).
cp -r "${API_DIR}" "${SITE_DIR}/api"
if [ ! -f "${SITE_DIR}/api/index.html" ]; then
    echo "error: the Doxygen API reference is missing from the site (${SITE_DIR}/api/index.html)" >&2
    exit 1
fi
echo "==> Embedded the API reference into ${SITE_DIR}/api"

# 6a. The root of the site: the MkDocs homepage of the project is a nested
#     document (the documentation index of the staged tree), so the root of the
#     built site carries no index of its own - the GitHub Pages deployment
#     serves the repository root URL of the site, and the root of the site gets
#     a small redirect page to the documentation home.
cat > "${SITE_DIR}/index.html" <<EOF
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Mr.Spawner</title>
<meta http-equiv="refresh" content="0; url=documentation/">
<link rel="canonical" href="documentation/">
</head>
<body>
<p>The Mr.Spawner documentation is in the <a href="documentation/">documentation
site</a>.</p>
</body>
</html>
EOF
echo "==> Wrote the root redirect page (${SITE_DIR}/index.html)"

# 6b. The redirect of the legacy Doxygen URLs: the gh-pages branch of the
#     project carried the Doxygen-only site until issue #63, so the deep links
#     of the old site (annotated.html, classes.html, the Doxygen search, ...)
#     no longer exist - the 404 page of the GitHub Pages deployment redirects
#     them to the new documentation site.
cat > "${SITE_DIR}/404.html" <<EOF
<!DOCTYPE html>
<html lang="en">
<head>
<meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>Mr.Spawner documentation</title>
<meta http-equiv="refresh" content="0; url=${SITE_URL}">
<link rel="canonical" href="${SITE_URL}">
<style>
body {
    align-items: center;
    background-color: #1f2430;
    color: #e6e6e6;
    display: flex;
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, sans-serif;
    justify-content: center;
    min-height: 100vh;
    margin: 0;
}
main {
    margin: 2rem;
    max-width: 34rem;
    text-align: center;
}
a {
    color: #7c8cf8;
}
code {
    background-color: #2a3040;
    border-radius: 0.2rem;
    padding: 0.1rem 0.3rem;
}
</style>
</head>
<body>
<main>
<h1>The page moved</h1>
<p>The Doxygen-only documentation page of Mr.Spawner was replaced by the
Material-style documentation site (issue #63): the API reference of the
project lives in the <a href="${SITE_URL}api/">api/</a> directory of the site
and every documentation page is navigable from the site.</p>
<p>You are redirected to the documentation site
(<a href="${SITE_URL}">${SITE_URL}</a>).</p>
</main>
</body>
</html>
EOF
echo "==> Wrote the legacy Doxygen URL redirect (${SITE_DIR}/404.html)"

# 7. The fast install and uninstall scripts of the project (issue #78): the
#     scripts of the repository are published in the root of the site, so the
#     agent is installed with the one command of the issue:
#
#       curl -fsSL https://quasarapp.github.io/mr.spawner/install.sh | sh
#
#     and the install is removed with:
#
#       curl -fsSL https://quasarapp.github.io/mr.spawner/uninstall.sh | sh
#
#     The scripts are POSIX sh scripts, the GitHub Pages deployment serves
#     them verbatim (the copy keeps the executable bit of the repository).
cp scripts/install.sh "${SITE_DIR}/install.sh"
cp scripts/uninstall.sh "${SITE_DIR}/uninstall.sh"
if [ ! -f "${SITE_DIR}/install.sh" ] || [ ! -f "${SITE_DIR}/uninstall.sh" ]; then
    echo "error: the fast install / uninstall scripts are missing from the site (${SITE_DIR})" >&2
    exit 1
fi
grep -q 'releases/latest' "${SITE_DIR}/install.sh" || {
    echo "error: the published install script is not the install script of the repository (${SITE_DIR}/install.sh)" >&2
    exit 1
}
echo "==> Published the fast install / uninstall scripts (${SITE_DIR}/install.sh, ${SITE_DIR}/uninstall.sh)"

# 8. The verification of the build: the site pages, the embedded API reference,
#    the search index of the Material theme, the fast install / uninstall
#    scripts of the project (issue #78) and the two primary action buttons of
#    the site header (the Download button of the latest release and the Read
#    API button of the API reference) are present in the built site.
test -f "${SITE_DIR}/index.html"
test -f "${SITE_DIR}/documentation/index.html"
test -f "${SITE_DIR}/documentation/plugins/index.html"
test -f "${SITE_DIR}/search/search_index.json"
test -f "${SITE_DIR}/install.sh"
test -f "${SITE_DIR}/uninstall.sh"
grep -q 'releases/latest' "${SITE_DIR}/documentation/usage/index.html"
grep -q 'api/index.html' "${SITE_DIR}/documentation/usage/index.html"
grep -q 'mrspawner-header-button' "${SITE_DIR}/documentation/index.html"
echo "==> Verified the site: the pages, the search index, the install / uninstall scripts and the Download / Read API buttons are present"

echo "==> The documentation site is ready: ${SITE_DIR}"
