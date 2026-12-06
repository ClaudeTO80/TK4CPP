# TK4CPP documentation

The API reference, the algorithm descriptions and the development manual are generated from the
source comments by [Doxygen](https://www.doxygen.nl/) (with [Graphviz](https://graphviz.org/) for
diagrams and [MathJax](https://www.mathjax.org/) for formulas). This folder contains the
configuration and the assets; the content lives in the sources and in the Markdown pages listed below.

## Files

| Path | Purpose |
| ---- | ------- |
| `Doxyfile.in` | Doxygen template, configured by CMake into the build tree |
| `CMakeLists.txt` | Defines the `docs` target and the list of input files |
| `mainpage.md` | Main page (`\mainpage`) with the module overview and the documentation map |
| `project/` | Status, roadmap and decision records, published as pages |
| `assets/tk4cpp-logo.svg` | Logo shown in the HTML header (`PROJECT_LOGO`) |

The repository `README.md` and `TODO.md` are also inputs, so they appear as pages.

## Building locally

```sh
cmake -S . -B build -DTK4CPP_BUILD_DOCS=ON -DTK4CPP_BUILD_TESTS=OFF
cmake --build build --target docs
xdg-open build/docs/html/index.html        # or open it in any browser
```

Requirements: Doxygen 1.9 or newer; Graphviz (`dot`) for diagrams. Without `dot` the build still
succeeds, but `@dot` blocks are not rendered and CMake prints a warning.

## Writing documentation in the sources

- Every public symbol gets a Doxygen comment: `@brief`, `@details`, `@param`, `@return`,
  `@throws`, `@pre`, `@post`, `@note`, `@warning`, `@see`.
- Algorithms: a `@par Algorithm` section with numbered steps, plus `@par Complexity` if meaningful.
- Formulas: inline `\f$ ... \f$`, display `\f[ ... \f]` (MathJax, TeX syntax).
- Diagrams: `@dot` ... `@enddot` blocks with Graphviz `digraph` or `graph` syntax.
- External references: markdown links under `@par References`.
- Comments are written in English, consistent with the rest of the code.

## Publishing (GitHub Pages)

The workflow `.github/workflows/docs.yml` runs on every push to `main`, builds the documentation,
and force-pushes the result as an orphan commit to the `gh-pages` branch. The one-time setting is
**Settings → Pages → Source: Deploy from a branch → `gh-pages` / `/ (root)`**. The site is then
available at `https://<owner>.github.io/TK4CPP/`.

The version shown in the documentation is `PROJECT_VERSION` from the root `CMakeLists.txt`.

## Checking coverage

Doxygen writes its warnings to `build/docs/doxygen-warnings.log`. Count the undocumented symbols with:

```sh
grep -c 'not documented' build/docs/doxygen-warnings.log
```
