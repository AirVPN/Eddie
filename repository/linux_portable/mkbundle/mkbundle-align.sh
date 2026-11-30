#!/bin/bash
# mkbundle (simple / --cross / --sdk mode) copies the runtime, then each embedded file at the next 4096-byte boundary,
# and the bundled Mono runtime maps all the files with one mmap starting at the offset of the first index entry
# (probe_embedded in mono/mini/main.c). Kernels with 16 KB or 64 KB pages (Asahi Linux, some arm64 distributions)
# refuse an offset that is not a multiple of the page size: "Error mapping file: mono_file_map_error failed ...
# error:Invalid argument". mkbundle has no option for the alignment.
#
#   mkbundle-align.sh sdk <target directory> <new directory>
#     Creates an SDK for "mkbundle --sdk <new directory>" equivalent to "--cross <target>": lib and etc are links to
#     the target, bin/mono is a copy padded with zeros so that mkbundle places the first file at a 64 KB boundary.
#   mkbundle-align.sh check <bundle>
#     Fails unless the first index entry of the bundle is at a 64 KB boundary.
set -euo pipefail

ALIGNMENT=65536
SIGNATURE="xmonkeysloveplay"

if [ "${1-}" = "sdk" ] && [ $# -eq 3 ]; then
	TARGET=$(realpath "$2")
	SDK=$3
	if [ ! -f "${TARGET}/bin/mono" ] || [ ! -d "${TARGET}/lib" ] || [ ! -d "${TARGET}/etc" ]; then
		echo "mkbundle-align: ${TARGET} is not an mkbundle target (bin/mono, lib, etc)" >&2
		exit 1
	fi
	mkdir -p "${SDK}/bin"
	ln -sfn "${TARGET}/lib" "${SDK}/lib"
	ln -sfn "${TARGET}/etc" "${SDK}/etc"
	cp -f "${TARGET}/bin/mono" "${SDK}/bin/mono"
	# First file offset written by mkbundle PackageMaker.AddFile: position + (4096 - position % 4096)
	RUNTIMESIZE=$(stat -c %s "${SDK}/bin/mono")
	FIRSTOFFSET=$(( RUNTIMESIZE + 4096 - RUNTIMESIZE % 4096 ))
	if (( FIRSTOFFSET % ALIGNMENT != 0 )); then
		truncate -s $(( (FIRSTOFFSET / ALIGNMENT + 1) * ALIGNMENT - 4096 )) "${SDK}/bin/mono"
	fi
elif [ "${1-}" = "check" ] && [ $# -eq 2 ]; then
	BUNDLE=$2
	# Trailer: int64 LE index offset, 16-byte signature. Index: int32 count, then per file int32 name length
	# (with the NUL), name, NUL, int64 offset, int32 size.
	BUNDLESIZE=$(stat -c %s "${BUNDLE}")
	if [ "$(tail -c 16 "${BUNDLE}")" != "${SIGNATURE}" ]; then
		echo "mkbundle-align: ${BUNDLE} has no mkbundle signature" >&2
		exit 1
	fi
	INDEXOFFSET=$(od -An -t u8 --endian=little -j $(( BUNDLESIZE - 24 )) -N 8 "${BUNDLE}" | tr -d ' ')
	NAMELENGTH=$(od -An -t u4 --endian=little -j $(( INDEXOFFSET + 4 )) -N 4 "${BUNDLE}" | tr -d ' ')
	FIRSTOFFSET=$(od -An -t u8 --endian=little -j $(( INDEXOFFSET + 8 + NAMELENGTH )) -N 8 "${BUNDLE}" | tr -d ' ')
	if (( FIRSTOFFSET % ALIGNMENT != 0 )); then
		printf 'mkbundle-align: %s: first file at 0x%x, not a multiple of %d\n' "${BUNDLE}" "${FIRSTOFFSET}" "${ALIGNMENT}" >&2
		exit 1
	fi
	printf 'mkbundle-align: %s: first file at 0x%x\n' "${BUNDLE}" "${FIRSTOFFSET}"
else
	echo "Usage: mkbundle-align.sh sdk <target directory> <new directory> | check <bundle>" >&2
	exit 2
fi
