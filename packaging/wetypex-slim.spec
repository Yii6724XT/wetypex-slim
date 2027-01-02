Name:           wetypex-slim
Version:        3.0.4.702
Release:        4%{?dist}
Summary:        Linux compatibility host, CLI/TUI, and backend for the WeType input engine

License:        MIT AND ISC AND BSD-2-Clause
ExclusiveArch:  x86_64

Source0:        %{name}-%{version}.tar.gz

Requires:       bubblewrap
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
BuildRequires:  glib2-devel
BuildRequires:  gzip
BuildRequires:  ibus-devel
BuildRequires:  json-c-devel
BuildRequires:  libcurl-devel >= 8.9
BuildRequires:  libcxx-devel
BuildRequires:  make
BuildRequires:  pkgconf-pkg-config
BuildRequires:  qt6-qtbase-devel >= 6.2
BuildRequires:  tar
BuildRequires:  wayland-devel

%description
WeTypeX-Slim provides a Linux x86-64 compatibility host, sandboxed backend,
clipboard sync daemon, shared icons, and management CLI/TUI for the original
WeType macOS x86-64 input engine. The upstream runtime is downloaded and
verified separately by the user and is not included in this package.

Install fcitx5-wetypex or ibus-wetypex to integrate with Fcitx5 or IBus.

%package -n fcitx5-wetypex
Summary:        Fcitx5 input method frontend for WeTypeX-Slim
Requires:       %{name}%{?_isa} = %{version}-%{release}
Requires:       fcitx5 >= 5.1
Supplements:    (%{name} and fcitx5)

%description -n fcitx5-wetypex
Fcitx5 5.1+ input method plugin for WeTypeX-Slim.

%package -n ibus-wetypex
Summary:        IBus input method frontend for WeTypeX-Slim
Requires:       %{name}%{?_isa} = %{version}-%{release}
Requires:       ibus
Supplements:    (%{name} and ibus)

%description -n ibus-wetypex
IBus input method engine and component descriptor for WeTypeX-Slim.

%prep
%autosetup -n %{name}-%{version}

%build
%cmake -DCMAKE_BUILD_TYPE=Release -DENABLE_FCITX5=ON -DENABLE_IBUS=ON
%cmake_build

%install
%cmake_install

%files
%license %{_datadir}/licenses/wetypex-slim/LICENSE
%license %{_datadir}/licenses/wetypex-slim/NOTICE
%license %{_datadir}/licenses/wetypex-slim/libkqueue-LICENSE
%doc README.md docs

%{_bindir}/wetypex

%{_libdir}/wetypex-slim/wetypex-engine-host
%{_libdir}/wetypex-slim/libkqueue.so*
%{_libdir}/wetypex-slim/locale.so
%{_libdir}/wetypex-slim/wcwss_bridge.so
%{_libdir}/wetypex-slim/wetypex-clipboard-set
%{_libdir}/wetypex-slim/wetypex-backend
%{_libdir}/wetypex-slim/wetypex-syncd

%{_datadir}/icons/hicolor/*/apps/wetypex-slim*.png
%{_datadir}/icons/hicolor/scalable/apps/wetypex-slim*.svg

%{_datadir}/wetypex-slim/prepare_macos_runtime.py
%{_datadir}/wetypex-slim/runtime-profiles.json
%{_datadir}/wetypex-slim/wetypex_cli/

%files -n fcitx5-wetypex
%{_libdir}/fcitx5/wetypex.so
%{_datadir}/fcitx5/addon/wetypex.conf
%{_datadir}/fcitx5/inputmethod/wetypex.conf

%files -n ibus-wetypex
%{_libexecdir}/ibus-engine-wetypex
%{_datadir}/ibus/component/wetypex.xml

%changelog
* Sun Dec 20 2026 WeTypeX maintainers <noreply@localhost> - 3.0.4.702-4
- Split RPM into wetypex-slim, fcitx5-wetypex, and ibus-wetypex
- Add shared wetypex-frontend core, IBus frontend, and curses TUI/config CLI
- Remove address heuristic, CapsLock tray indicator, and redundant Shift/Ctrl toggles
- Require fcitx5 >= 5.1 instead of only fcitx5-libs in fcitx5-wetypex

* Sat Dec 19 2026 WeTypeX maintainers <noreply@localhost> - 3.0.4.702-3
- Add configurable password input field protection switch
- Implement dispatch_async_f shim to avoid engine host crash on cloud
  candidate callbacks

* Sat Dec 19 2026 WeTypeX maintainers <noreply@localhost> - 3.0.4.702-2
- Prevent support-dir locale.so from shadowing Python stdlib locale
- Allow official CDN redirects when downloading the runtime archive

* Sat Dec 19 2026 WeTypeX maintainers <noreply@localhost> - 3.0.4.702-1
- Initial RPM packaging for Fedora 45
