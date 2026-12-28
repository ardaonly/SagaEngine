# Tests and CI

Saga's tests are registered with CTest and grouped into suites. The same
suites run on your computer and on GitHub, so a red run on GitHub can be
repeated at home.

## Running tests

On Windows:

```powershell
.\scripts\test.ps1 -L suite-quick     # the quick suite
.\scripts\test.ps1                    # everything
.\scripts\test.ps1 -R Tilemap         # tests whose name matches
```

On Linux, `python3 Tools/Developer/CI/run_suite.py quick` builds what the
suite needs and runs it, and `python3 Tools/Developer/CI/run_suite.py --list`
lists the suites.

## Suites

| Suite | What it covers |
| --- | --- |
| `quick` | Repository rules, licensing, architecture, chosen native modules and the project tools. Run it before every push. |
| `native-fast` | Runtime and editor module tests that need no display. |
| `managed-tools` | Start-up of the freshly built `sagaproject`, `sagascript` and `sagapack` on their private runtime. |
| `architecture` | Module ownership and the allowed dependencies. |
| `headless` | The runtime and the samples played without a window, with fixed results. |
| `fuzz` | The network decoders replay their saved inputs and get a short burst of random ones. |
| `product-xcb` | The editor's workflows in a real X11 window. Needs a display. |
| `standalone` | Export: snapshots, staging, checking and publishing a game folder. |

GPU tests are left out unless you build with
`SAGA_ENABLE_GPU_TEST_EXECUTION=ON` on a computer with a graphics card.
Benchmarks, load and stress tests have labels of their own and never run as
part of `quick`.

## What GitHub runs

| Workflow | When | What it does |
| --- | --- | --- |
| **Checks** | Every push | Leftover conflict markers, module boundaries, duplicate types, unused files, leaked secrets and broken links. Also lists spelling, formatting and likely bugs as advice. |
| **Product** | Every push to `main` that touches code | Builds Windows and Linux, uploads the downloads, and tries the packages on clean machines. |
| **Windows package tests** | After each Product build and before a release | Starts the package on a machine that did not build it, installs and removes the installer, and exports and plays a game. |
| **Tests** | Pull requests, every Sunday, and by hand | Builds both platforms and runs every registered test. A test that fails is run once more and named in a warning if it then passes. |
| **Deep checks** | On a schedule, and by hand | Address, undefined-behavior and thread sanitizers, coverage, mutation testing, nightly fuzzing, GPU tests on a software driver, and the editor's UI tests on X11. |
| **Dependencies** | When the dependency list changes, and monthly | Builds the third-party libraries once and caches them for the other workflows. |
| **Release** | When a `v*` tag is pushed | See [Releasing Saga](releasing.md). |
| **Publish SagaWiki** | Changes to the wiki, and after each Tests run | Builds and checks this wiki and publishes it to GitHub Pages with the test status page. |

The [test status page](https://ardaonly.github.io/SagaEngine/status.html)
shows the last twelve Tests runs on `main`, per platform.

## Writing a test

- Put a module's tests in its own `Tests` folder, next to the code.
- Tests that cross modules go under the root `Tests` folder, by kind:
  `Unit`, `Integration`, `Contract`, `Architecture`, `GPU`, `Fuzz`, `Load` or
  `Performance`.
- Tests for the C# tools live next to each tool under `Tools/`.
- Make results fixed: use the same seed, the same frame count and no wall
  clock, so a test fails the same way every time.
- Add the test to a suite in `cmake/testing/SagaTestSuites.cmake` if it
  should run with `quick` or another suite.
