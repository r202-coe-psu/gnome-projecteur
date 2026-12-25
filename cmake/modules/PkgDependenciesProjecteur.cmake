list(APPEND _PkgDeps_Projecteur_archlinux
  "glib2"
  "glibmm-2.68"
  "gtkmm-4.0>=4.14"
  "libadwaita>=1.6"
  "libsigc++-3.0"
  "gnome-shell>=48"
  "udev"
)

list(APPEND _PkgDepsMake_Projecteur_archlinux
  "fakeroot" "awk" "cmake>=3.25" "gettext" "make" "lsb-release" "tar" "pkgconf"
)

set(_PkgDeps_Projecteur_debian "udev, gnome-shell (>= 48)")
set(_PkgDeps_Projecteur_ubuntu "udev, gnome-shell (>= 48)")
set(_PkgDeps_Projecteur_fedora "systemd-udev, gnome-shell >= 48")
set(_PkgDeps_Projecteur_opensuse "udev, gnome-shell >= 48")

list(APPEND PkgDependencies_MAP_Projecteur
  "archlinux::_PkgDeps_Projecteur_archlinux"
  "arch::_PkgDeps_Projecteur_archlinux"
  "debian::_PkgDeps_Projecteur_debian"
  "ubuntu::_PkgDeps_Projecteur_ubuntu"
  "fedora::_PkgDeps_Projecteur_fedora"
  "opensuse::_PkgDeps_Projecteur_opensuse"
  "opensuse-tumbleweed::_PkgDeps_Projecteur_opensuse"
)

list(APPEND PkgDependenciesMake_MAP_Projecteur
  "archlinux::_PkgDepsMake_Projecteur_archlinux"
  "arch::_PkgDepsMake_Projecteur_archlinux"
)
