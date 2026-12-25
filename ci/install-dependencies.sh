#!/usr/bin/env bash
set -euo pipefail

target="${1:?usage: install-dependencies.sh TARGET}"

case "$target" in
  archlinux)
    pacman -Syu --noconfirm --needed \
      base-devel cmake gettext git just pacman-contrib pkgconf \
      glib2 glibmm-2.68 gtkmm-4.0 libadwaita libsigc++-3.0
    ;;
  fedora-44|fedora-rawhide)
    dnf -y -q install \
      gcc-c++ cmake gettext git pkgconf-pkg-config systemd-devel rpm-build \
      glib2-devel glibmm2.68-devel gtkmm4.0-devel libadwaita-devel libsigc++30-devel
    ;;
  tumbleweed)
    zypper -qn refresh
    zypper -qn install -y \
      gcc-c++ cmake gettext-tools git-core gawk pkgconf-pkg-config libudev-devel \
      rpm-build glib2-devel glibmm2_68-devel gtkmm4-devel libadwaita-devel \
      libsigc++3-devel
    ;;
  debian-testing|debian-sid|ubuntu-26.10)
    export DEBIAN_FRONTEND=noninteractive
    apt-get update -qq
    apt-get install -y -qq \
      build-essential cmake dpkg-dev file gettext git pkg-config udev libudev-dev \
      libglib2.0-dev libglib2.0-dev-bin libglibmm-2.68-dev libgtkmm-4.0-dev \
      libadwaita-1-dev libsigc++-3.0-dev
    ;;
  *)
    echo "error: unsupported CI target: $target" >&2
    exit 2
    ;;
esac

case "$target" in
  debian-testing)
    . /etc/os-release
    if [[ "${VERSION_CODENAME:-}" != "forky" ]]; then
      echo "error: debian-testing no longer identifies as forky" >&2
      exit 1
    fi
    ;;
  ubuntu-26.10)
    . /etc/os-release
    if [[ "${VERSION_ID:-}" != "26.10" ]]; then
      echo "error: ubuntu:devel is no longer Ubuntu 26.10" >&2
      exit 1
    fi
    ;;
esac
