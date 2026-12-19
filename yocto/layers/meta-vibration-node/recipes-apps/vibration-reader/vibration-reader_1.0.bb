SUMMARY = "Spectrum reader"
DESCRIPTION = "Reads the spectra the M33 sends over RPMsg (/dev/rpmsg0), checks them and shows them. \
The first piece of the detection daemon."
LICENSE = "MIT"
LIC_FILES_CHKSUM = "file://${COMMON_LICENSE_DIR}/MIT;md5=0835ade698e0bcf8506ecda2f7b4f302"

# The message layout is defined once, in the M33 app, and used by both sides (ADR-0018). Add its
# directory to the places bitbake searches for file:// sources, so the header is taken from there
# instead of copied into this layer. ${THISDIR} is this recipe's directory; five levels up is the
# top of my repository. ":=" expands it here, while ${THISDIR} still means this file.
FILESEXTRAPATHS:prepend := "${THISDIR}/../../../../../firmware/vibration-m33/src:"

# vibration-reader.c from files/ next to this recipe, spectrum_message.h from the M33 app.
# bitbake keeps a checksum of both: a change in either rebuilds the reader.
SRC_URI = "file://vibration-reader.c \
           file://spectrum_message.h \
"

# In this Yocto release (scarthgap) do_unpack copies local files straight into WORKDIR; build there.
S = "${WORKDIR}"

# No build system: call the cross-compiler directly, as for vibration-hello. The header sits next
# to the .c in ${S}, so #include "spectrum_message.h" finds it without an -I option.
# -Wall -Wextra: in C, many mistakes are only warnings, so ask for all of them (ADR-0018).
do_compile() {
    ${CC} ${CFLAGS} ${LDFLAGS} -Wall -Wextra ${S}/vibration-reader.c -o ${B}/vibration-reader
}

do_install() {
    install -d ${D}${bindir}
    install -m 0755 ${B}/vibration-reader ${D}${bindir}/vibration-reader
}
