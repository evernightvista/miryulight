Name:           miryulight
Version:        45.0.0
Release:        1%{?dist}
Summary:        Lightweight system monitor for Linux desktops

License:        GPL-3.0-or-later
URL:            https://github.com/evernightvista/miryulight
Source0:        https://github.com/evernightvista/miryulight/archive/refs/heads/main.zip

BuildRequires:  cmake
BuildRequires:  gcc-c++
BuildRequires:  extra-cmake-modules
BuildRequires:  qt6-qtbase-devel
BuildRequires:  kf6-kcoreaddons-devel
BuildRequires:  kf6-kconfig-devel
BuildRequires:  kf6-ki18n-devel
BuildRequires:  kf6-kwidgetsaddons-devel
BuildRequires:  kf6-kcolorscheme-devel
BuildRequires:  flatpak-devel
BuildRequires:  gettext
BuildRequires:  desktop-file-utils
BuildRequires:  pkgconfig

Requires:       hicolor-icon-theme
Requires:       flatpak-libs
Requires:       polkit

%description
MiryuLight is a system monitor for Linux desktops. It shows overall CPU,
GPU, memory and swap usage, network and disk throughput, temperatures and
fan speeds, lists running processes and groups them into applications,
reports battery state and history through UPower, and visualises disk
usage with clean-up helpers for caches, logs, trash, Flatpak and Steam.

Ending or stopping a process that belongs to another user is protected by
polkit (action org.miryugaming.miryulight).

%prep
%autosetup -n %{name}-main

%build
%cmake \
    -DCMAKE_BUILD_TYPE=Release \
    -DMIRYULIGHT_USE_KF6=ON
%cmake_build

%install
%cmake_install
desktop-file-validate %{buildroot}%{_datadir}/applications/org.miryugaming.miryulight.desktop

%files
%license LICENSES/GPL-3.0-or-later.txt
%{_bindir}/miryulight
%{_libexecdir}/miryulight-kill
%{_datadir}/applications/org.miryugaming.miryulight.desktop
%{_datadir}/kglobalaccel/org.miryugaming.miryulight.desktop
%{_datadir}/icons/hicolor/scalable/apps/miryulight.svg
%{_datadir}/polkit-1/actions/org.miryugaming.miryulight.policy
%{_datadir}/locale/*/LC_MESSAGES/miryulight.mo

%changelog
* Mon Nov 30 2026 KairikiFedora <13278297951@sina.cn> - 45.0.0-1
- Initial Release