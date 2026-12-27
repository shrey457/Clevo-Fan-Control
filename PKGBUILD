# Maintainer: Shreyash <https://github.com/shrey457>
pkgname=fan-control
pkgver=2.0.0
pkgrel=1
pkgdesc="Native C/GTK4 EC fan control utility and thermal dashboard for Clevo and Acer laptops"
arch=('x86_64' 'aarch64')
url="https://github.com/shrey457/Clevo-Fan-Control"
license=('GPL3')
depends=('gtk4' 'libcap' 'polkit')
makedepends=('gcc' 'make' 'pkgconf' 'gtk4')
install=packaging/fan-control.install
source=()
sha256sums=()

build() {
    cd "${srcdir}"
    make all
}

package() {
    cd "${srcdir}"
    make DESTDIR="${pkgdir}" PREFIX=/usr install
}
