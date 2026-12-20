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

# My sources from files/ next to this recipe, spectrum_message.h from the M33 app. Every file is
# listed, headers too: bitbake copies only what is listed, and keeps a checksum of each, so a
# change in any of them rebuilds the reader.
SRC_URI = "file://vibration-reader.c \
           file://spectrum.h \
           file://spectrum_receiver.c \
           file://spectrum_receiver.h \
           file://peaks.c \
           file://peaks.h \
           file://spectrum_csv.c \
           file://spectrum_csv.h \
           file://spectrum_timing.c \
           file://spectrum_timing.h \
           file://spectrum_message.h \
"

# In this Yocto release (scarthgap) do_unpack copies local files straight into WORKDIR; build there.
S = "${WORKDIR}"

# No build system: call the cross-compiler directly, as for vibration-hello. One command compiles
# every .c file and links them into one program; the headers are not listed, the compiler finds
# them through the #include lines, next to the .c files in ${S} (no -I option needed).
# -Wall -Wextra: in C, many mistakes are only warnings, so ask for all of them (ADR-0018).
do_compile() {
    ${CC} ${CFLAGS} ${LDFLAGS} -Wall -Wextra \
        ${S}/vibration-reader.c \
        ${S}/spectrum_receiver.c \
        ${S}/peaks.c \
        ${S}/spectrum_csv.c \
        ${S}/spectrum_timing.c \
        -o ${B}/vibration-reader
}

do_install() {
    install -d ${D}${bindir}
    install -m 0755 ${B}/vibration-reader ${D}${bindir}/vibration-reader
}
