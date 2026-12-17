# Debian packages for Ubuntu

Build once per Ubuntu release, inside that release. A `.deb` records the
library versions it was linked against (`dpkg-shlibdeps` writes `Depends:`), so
a package built on 26.04 does not install on 24.04.

```sh
packaging/deb/build.sh 24.04          # -> build/deb-24.04/package/<name>_<ver>_ubuntu24.04_amd64.deb
packaging/deb/build.sh 26.04          # -> build/deb-26.04/package/<name>_<ver>_ubuntu26.04_amd64.deb

# install into a fresh container of the same release: ldd, plugin, launch,
# desktop-file-validate, appstreamcli
packaging/deb/test-install.sh 24.04 build/deb-24.04/package/*.deb
packaging/deb/test-install.sh 24.04 build/deb-24.04/package/*.deb --no-install-recommends
```

Both scripts need Docker and nothing else, and neither needs root on the host.
`build.sh` runs the container as you, so the build tree stays yours. It uses half
the cores and a gigabyte of memory per job; set `BAZASHI_BUILD_JOBS` to change that.

Without Docker, on the release you are targeting, with the build dependencies
from `Dockerfile` installed:

```sh
cmake --preset release -B build/deb-$(. /etc/os-release; echo $VERSION_ID) -DBAZASHI_BUILD_TESTS=OFF
cmake --build build/deb-<release>
cpack --config build/deb-<release>/CPackConfig.cmake -G DEB -B build/deb-<release>/package
```

What goes into the package, and why, is in `cmake/Packaging.cmake`, including
the list of third-party licence files installed under `/usr/share/doc/<name>/`.
The DEP-5 `copyright` file and `changelog.Debian.gz` come from
`cmake/DebianDocs.cmake`. The changelog entry is dated from `SOURCE_DATE_EPOCH`
if set, otherwise from the last commit, so building outside a git checkout
needs `SOURCE_DATE_EPOCH`.
