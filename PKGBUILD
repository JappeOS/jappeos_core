# Maintainer: Jappe02 <Jappe00001@gmail.com>
pkgbase=jappeos_core
pkgname=(
  'jappeos_core'
  'jappeos_notification_manager'
  'jappeos_system_notification_agent'
  'jappeos_authentication_agent'
  'jappeos_virtual_realityd'
)
pkgver=2.12.0
_tag=dev-v2.12.0-2
pkgrel=2
arch=('x86_64')
url="https://github.com/JappeOS/$pkgbase"
license=('AGPL-3.0-or-later')
makedepends=(
  'git'
  'cmake>=3.31'
  'ninja'
  'pkgconf'
  'dbus'
  'pam'
  'glib2'
  'networkmanager'
  'libpipewire'
  'libpulse'
  'parted'
  'libxkbcommon'
  'icu'
  'polkit'
  'systemd-libs'
)
backup=(
  'etc/pam.d/jappeos-greeter'
  'etc/pam.d/jappeos-login'
  'etc/pam.d/jappeos-login-nopassword'
  'etc/pam.d/jappeos-unlock'
)
source=("$pkgbase-$pkgver.tar.gz::$url/archive/refs/tags/$_tag.tar.gz")
sha256sums=('SKIP')

build() {
  cd "$srcdir/$pkgbase-$_tag"

  # jappeos_core

  cmake -S jappeos_core -B jappeos_core/build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr
  cmake --build jappeos_core/build

  # jappeos_notification_manager

  cmake -S jappeos_notification_manager -B jappeos_notification_manager/build -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_INSTALL_PREFIX=/usr
  cmake --build jappeos_notification_manager/build

  # jappeos_system_notification_agent

  cmake -S jappeos_system_notification_agent -B jappeos_system_notification_agent/build -G Ninja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_INSTALL_PREFIX=/usr
  cmake --build jappeos_system_notification_agent/build

  # jappeos_authentication_agent

  cmake -S jappeos_authentication_agent -B jappeos_authentication_agent/build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr
  cmake --build jappeos_authentication_agent/build

  # jappeos_virtual_realityd

  cmake -S jappeos_virtual_realityd -B jappeos_virtual_realityd/build -G Ninja \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX=/usr
  cmake --build jappeos_virtual_realityd/build
}

package_jappeos_core() {
  pkgdesc="Core system daemon for JappeOS."
  depends=(
    'dbus'
    'systemd'
    'pacman'
    'udev'
    'pam'
    'glib2'
    'networkmanager'
    'libpipewire'
    'libpulse'
    'parted'
    'libxkbcommon'
    'xkeyboard-config'
    'icu'
  )

  cd "$srcdir/$pkgbase-$_tag"

  DESTDIR="$pkgdir" cmake --install jappeos_core/build
  install -Dm644 LICENSE "$pkgdir/usr/share/licenses/jappeos_core/LICENSE"
}

package_jappeos_notification_manager() {
  pkgdesc="Session notification daemon for JappeOS."
  depends=(
    'dbus'
    'systemd'
    'pacman'
    'glib2'
  )

  cd "$srcdir/$pkgbase-$_tag"

  DESTDIR="$pkgdir" cmake --install jappeos_notification_manager/build
  install -Dm644 LICENSE "$pkgdir/usr/share/licenses/jappeos_notification_manager/LICENSE"
}

package_jappeos_system_notification_agent() {
  pkgdesc="System notification agent for JappeOS."
  depends=(
    'dbus'
    'systemd'
    'pacman'
    'glib2'
    "jappeos_core=$pkgver-$pkgrel"
    "jappeos_notification_manager=$pkgver-$pkgrel"
  )

  cd "$srcdir/$pkgbase-$_tag"

  DESTDIR="$pkgdir" cmake --install jappeos_system_notification_agent/build
  install -Dm644 LICENSE "$pkgdir/usr/share/licenses/jappeos_system_notification_agent/LICENSE"
}

package_jappeos_authentication_agent() {
  pkgdesc="Polkit authentication agent for JappeOS."
  depends=(
    'dbus'
    'systemd'
    'systemd-libs'
    'glib2'
    'polkit'
    'gcc-libs'
    'glibc'
  )

  cd "$srcdir/$pkgbase-$_tag"

  DESTDIR="$pkgdir" cmake --install jappeos_authentication_agent/build
  install -Dm644 LICENSE "$pkgdir/usr/share/licenses/jappeos_authentication_agent/LICENSE"
}

package_jappeos_virtual_realityd() {
  pkgdesc="Virtual reality management daemon for JappeOS."
  depends=(
    'dbus'
    'systemd'
    'glibc'
    'gcc-libs'

    # OpenXR
    'openxr'

    # VR backend
    'wivrn-server'

    # OpenVR compatibility
    'xrizer'
    'opencomposite'
  )

  cd "$srcdir/$pkgbase-$_tag"

  DESTDIR="$pkgdir" cmake --install jappeos_virtual_realityd/build
  install -Dm644 LICENSE "$pkgdir/usr/share/licenses/jappeos_virtual_realityd/LICENSE"
}