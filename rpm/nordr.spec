# ============================================================================
# RPM-spec til Nordr — kompasdiagnostik til Jolla Phone 2026 (Sailfish OS).
#
# Bygges med Sailfish SDK (mb2/sfdk) til aarch64, eller generisk med
# rpmbuild + cross-værktøjskæden (se tools/build_rpm.sh og CI).
# Kilde-tarball (Source0) laves af tools/build_rpm.sh via `git archive`.
# ============================================================================

%define debug_package %{nil}

Name:           nordr
Version:        0.1.11
Release:        1
Summary:        Kompasdiagnostik (magnetometer) til Jolla Phone 2026 / Sailfish OS
License:        GPL-3.0-or-later
URL:            https://github.com/storefyr/Nordr
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  cmake >= 3.16
BuildRequires:  make
BuildRequires:  gcc-c++
BuildRequires:  pkgconfig(sdl2)
BuildRequires:  pkgconfig(SDL2_ttf)

%description
Nordr er IKKE en kompas-app — det er et kompasdiagnostikværktøj (CLI
nordr-kompas-diag), der viser præcis hvad magnetometeret på Jolla Phone 2026
leverer, og hvorfor et kompas kan drive:

- scan: komplet inventar af alle kompas-veje — sensord over system-D-Bus
  (service, manager, ALLE sensor-noder, Introspect-XML, Properties.GetAll),
  IIO/sysfs (in_mag_*, name/scale/offset/sampling_frequency) og evdev
  (/dev/input/event* med navne og ABS-kapacitet), samt sailjail/miljø.
- live: streamer rå x/y/z, feltstyrke |B|, målt Hz, forstyrrelses-afvigelse,
  heading i alle fire nål-konventioner + NORDR_HEADING_OFFSET,
  tilt-kompenseret heading (kræver accel-kilde) og løbende min/max pr. akse.
- calibrate: kugle-fit (hårdjern-offset + feltstyrke) over en bevægelses-
  sekvens, med vejledning til nål-kalibrering.
- selftest: syntetiske scenarier uden hardware (kører også under qemu i CI).

Ingen eksterne afhængigheder: libdbus-1 dlopen'es ved køretid, og al
D-Bus/IIO/evdev-kode kører i isolerede, timeout-bevogtede child-processer,
så et hængt driver-kald aldrig kan fryse eller crashe værktøjet.

%prep
%setup -q -n %{name}-%{version}

%build
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel

%install
DESTDIR=%{buildroot} cmake --install build --prefix /usr
# App-ikon i app-rækken (lipstick understøtter ikke Terminal=true — derfor en
# rigtig SDL2-GUI, software-renderet som i Fastgrundr).
install -D -m 0644 packaging/nordr-kompas-diag.desktop \
    %{buildroot}%{_datadir}/applications/nordr-kompas-diag.desktop
install -D -m 0644 packaging/nordr-kompas-diag.svg \
    %{buildroot}%{_datadir}/icons/hicolor/scalable/apps/nordr-kompas-diag.svg

%files
%license LICENSE
%{_bindir}/nordr-kompas-diag
%{_bindir}/nordr-kompas-diag-gui
%{_datadir}/applications/nordr-kompas-diag.desktop
%{_datadir}/icons/hicolor/scalable/apps/nordr-kompas-diag.svg
