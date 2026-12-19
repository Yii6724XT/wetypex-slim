Name:           wetypex-slim
Version:        3.0.4.702
Release:        3%{?dist}
Summary:        Fcitx5 input method frontend for the WeType input engine

License:        MIT AND ISC AND BSD-2-Clause
ExclusiveArch:  x86_64

Source0:        %{name}-%{version}.tar.gz

Requires:       bubblewrap
Requires:       fcitx5-libs >= 5.1
Requires:       json-c
Requires:       libcurl >= 8.9
Requires:       libcxx
Requires:       libcxxabi
Requires:       python3
Requires:       qt6-qtbase-gui
Requires:       wl-clipboard

BuildRequires:  clang
BuildRequires:  cmake >= 3.16
BuildRequires:  fcitx5-devel >= 5.1
BuildRequires:  gcc
BuildRequires:  gcc-c++
BuildRequires:  git
BuildRequires:  gzip
BuildRequires:  json-c-devel
BuildRequires:  libcurl-devel >= 8.9
BuildRequires:  libcxx-devel
BuildRequires:  make
BuildRequires:  pkgconf-pkg-config
BuildRequires:  qt6-qtbase-devel >= 6.2
BuildRequires:  tar
BuildRequires:  wayland-devel

%description
WeTypeX is an unofficial Fcitx5 input method plugin that loads the original
WeType macOS x86-64 input engine through a Linux compatibility host. The
upstream runtime is downloaded and verified separately by the user and is not
included in this package.

%prep
%autosetup -n %{name}-%{version}

%build
%cmake -DCMAKE_BUILD_TYPE=Release
%cmake_build

%install
%cmake_install

%files
%license %{_datadir}/licenses/wetypex-slim/LICENSE
%license %{_datadir}/licenses/wetypex-slim/NOTICE
%license %{_datadir}/licenses/wetypex-slim/libkqueue-LICENSE
%doc README.md docs

%{_bindir}/wetypex

%{_libdir}/fcitx5/wetypex.so

%{_libdir}/wetypex-slim/wetypex-engine-host
%{_libdir}/wetypex-slim/libkqueue.so*
%{_libdir}/wetypex-slim/locale.so
%{_libdir}/wetypex-slim/wcwss_bridge.so
%{_libdir}/wetypex-slim/wetypex-clipboard-set
%{_libdir}/wetypex-slim/wetypex-backend
%{_libdir}/wetypex-slim/wetypex-syncd

%{_datadir}/fcitx5/addon/wetypex.conf
%{_datadir}/fcitx5/inputmethod/wetypex.conf
%{_datadir}/icons/hicolor/*/apps/wetypex-slim*.png
%{_datadir}/icons/hicolor/scalable/apps/wetypex-slim*.svg

%{_datadir}/wetypex-slim/prepare_macos_runtime.py
%{_datadir}/wetypex-slim/runtime-profiles.json
%{_datadir}/wetypex-slim/wetypex_cli/

%changelog
* Sat Dec 19 2026 WeTypeX maintainers <noreply@localhost> - 3.0.4.702-3
- Add configurable password input field protection switch
- Implement dispatch_async_f shim to avoid engine host crash on cloud
  candidate callbacks

* Sat Dec 19 2026 WeTypeX maintainers <noreply@localhost> - 3.0.4.702-2
- Prevent support-dir locale.so from shadowing Python stdlib locale
- Allow official CDN redirects when downloading the runtime archive

* Sat Dec 19 2026 WeTypeX maintainers <noreply@localhost> - 3.0.4.702-1
- Initial RPM packaging for Fedora 45
