# Third-party dependencies

Every dependency must be permissively licensed and pinned to an exact version
(see `CONTRIBUTING.md`). Currently:

| Dependency | How | Version | License |
|---|---|---|---|
| doctest | Vendored in `doctest/` (single header used by unit tests) | see `doctest/doctest.h` header | MIT |
| SDL3 | Fetched at configure time by `engine/platform/CMakeLists.txt` (exact tarball URL + `SHA256=` hash, built static) | 3.4.22 (pinned in the platform CMake file; update there) | zlib |

SDL3 is not committed to this repository; CMake downloads and hash-verifies
`SDL3-3.4.22.tar.gz` on first configure. Its license text ships inside that
tarball (`SDL3-3.4.22/LICENSE.txt`).
