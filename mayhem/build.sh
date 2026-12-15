#!/usr/bin/env bash
#
# mayhem/build.sh — build the OpenRGB fuzz harnesses and the functional self-test.
#
# OpenRGB's own build is qmake + Qt (GUI). The parts that read untrusted data (RGBController
# description (de)serialisation, ProfileManager, SettingsManager, NetworkServer/NetworkClient,
# ResourceManager) are Qt-free, so this compiles exactly those upstream sources with clang, the
# same defines qmake passes, and links them against libhidapi/libusb from apt. No Controllers/*
# sources are linked, so no hardware detector is registered.
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH

: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
: "${SRC:=/mayhem}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS

cd "$SRC"

CORE_SRCS=(
  RGBController/RGBController.cpp
  RGBController/RGBController_Dummy.cpp
  RGBController/RGBController_Network.cpp
  RGBController/RGBControllerKeyNames.cpp
  StringUtils.cpp
  JsonUtils.cpp
  MathUtils.cpp
  LogManager.cpp
  ResourceManager.cpp
  DetectionManager.cpp
  ProfileManager.cpp
  SettingsManager.cpp
  NetworkServer.cpp
  NetworkClient.cpp
  NetworkProtocol.cpp
  net_port/net_port.cpp
  serial_port/serial_port.cpp
  serial_port/find_usb_serial_port_linux.cpp
  i2c_smbus/i2c_smbus.cpp
  cli.cpp
  AutoStart/AutoStart.cpp
  AutoStart/AutoStart-Linux.cpp
  # Device controllers driven over a mocked hidapi by their harnesses. Their *Detect.cpp files
  # (which self-register detectors) are deliberately not linked.
  Controllers/HIDLampArrayController/HIDLampArrayController.cpp
  Controllers/HIDLampArrayController/RGBController_HIDLampArray.cpp
  Controllers/QMKController/QMKVialRGBController/QMKVialRGBController.cpp
  Controllers/QMKController/QMKVialRGBController/RGBController_QMKVialRGB.cpp
  Controllers/QMKController/QMKKeycodes.cpp
  Controllers/MSIMotherboardController/MSIMotherboard185Controller/MSIMotherboard185Controller.cpp
  Controllers/MSIMotherboardController/MSIMotherboard185Controller/RGBController_MSIMotherboard185.cpp
  # Govee LAN controller: its UDP JSON parser (ReceiveBroadcast) is fuzzed directly.
  Controllers/GoveeController/GoveeController.cpp
  qt/hsv.cpp
)
for f in SPDAccessor/*.cpp; do CORE_SRCS+=("$f"); done

INCLUDES=(-I. -IRGBController -Idependencies/json -Inet_port -Ii2c_smbus -Ihidapi_wrapper -Iinterop
          -ISPDAccessor -IKeyboardLayoutManager -Iserial_port -Isuper_io -Iscsiapi -Idmiinfo -Ipci_ids
          -ISuspendResume -IAutoStart -IControllers/HIDLampArrayController -IControllers/MSIMotherboardController -IControllers/MSIMotherboardController/MSIMotherboard185Controller -IControllers/QMKController -IControllers/QMKController/QMKVialRGBController -IControllers/GoveeController -Iqt -Idependencies/mdns -I/usr/include/hidapi -I/usr/include/libusb-1.0)
DEFINES=(-DVERSION_STRING=\"mayhem\" -DBUILDDATE_STRING=\"mayhem\" -DGIT_COMMIT_ID=\"mayhem\"
         -DGIT_COMMIT_DATE=\"mayhem\" -DGIT_BRANCH=\"mayhem\" -DHID_HOTPLUG_ENABLED=0)
LIBS=(-lhidapi-hidraw -lusb-1.0 -lpthread -ldl)

# compile_core <outdir> <flags...>: compile every CORE_SRCS file into <outdir> (in parallel, always
# from scratch so a re-run after a source/header edit is never stale) and archive them.
INC_STR="${INCLUDES[*]}" ; DEF_STR="${DEFINES[*]}"
export INC_STR DEF_STR
compile_one() {
  local out="$1" src="$2" extra=""
  # HIDLampArray binds references to fields of its PACK()ed HID report structs, which UBSan's
  # alignment check reports for every lamp (harmless on x86); relax only that check, only here.
  case "$src" in Controllers/HIDLampArrayController/*) [[ "$CORE_FLAGS" == *-fsanitize=*undefined* ]] && extra="-fno-sanitize=alignment" ;; esac
  echo "CXX $src"
  $CXX -std=c++17 $CORE_FLAGS $extra $DEF_STR $INC_STR -c "$src" -o "$out/$(echo "$src" | tr / _).o"
}
export -f compile_one
compile_core() {
  local out="$1"; shift
  CORE_FLAGS="$*"; export CORE_FLAGS
  rm -rf "$out"; mkdir -p "$out"
  printf '%s\n' "${CORE_SRCS[@]}" | xargs -P "$MAYHEM_JOBS" -n 1 bash -c 'compile_one "$0" "$1"' "$out"
  ar rcs "$out/libopenrgb_core.a" "$out"/*.o
}

# UBSan's nonnull-attribute check is relaxed (only that check; ASan and the rest of UBSan stay on
# and halting): matrix_map_type::Set() (RGBControllerInterface.h) memcpy/memsets a zero-sized
# std::vector's data() (NULL) for every empty matrix map, i.e. on every controller description, so
# the check fired on every input, valid seeds included, and hid everything else.
SANITIZER_FLAGS="$SANITIZER_FLAGS${SANITIZER_FLAGS:+ -fno-sanitize=nonnull-attribute}"

HARNESSES=(fuzz_profile_legacy fuzz_profile_json fuzz_settings fuzz_sdk_server fuzz_hid_lamparray fuzz_qmk_vialrgb fuzz_msi_185 fuzz_govee_lan)

# 1) Sanitized core + harnesses (libFuzzer binary and standalone reproducer for each).
FUZZ_OUT=build/mayhem-fuzz
compile_core "$FUZZ_OUT" $SANITIZER_FLAGS $DEBUG_FLAGS -fsanitize=fuzzer-no-link -O1
$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c mayhem/lsan_off.cc -o "$FUZZ_OUT/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$FUZZ_OUT/standalone_main.o"
for h in "${HARNESSES[@]}"; do
  $CXX -std=c++17 $SANITIZER_FLAGS $DEBUG_FLAGS -O1 "${DEFINES[@]}" "${INCLUDES[@]}" -Imayhem/harnesses \
    -c "mayhem/harnesses/$h.cpp" -o "$FUZZ_OUT/$h.o"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$FUZZ_OUT/$h.o" "$FUZZ_OUT/lsan_off.o" \
    "$FUZZ_OUT/libopenrgb_core.a" "${LIBS[@]}" -o "/mayhem/$h"
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS "$FUZZ_OUT/$h.o" "$FUZZ_OUT/standalone_main.o" "$FUZZ_OUT/lsan_off.o" \
    "$FUZZ_OUT/libopenrgb_core.a" "${LIBS[@]}" -o "/mayhem/$h-standalone"
done

# 2) Functional self-test with normal flags (independent unsanitized build of the same sources).
TEST_OUT=build/mayhem-test
compile_core "$TEST_OUT" -O1 $COVERAGE_FLAGS
$CXX -std=c++17 -O1 $COVERAGE_FLAGS "${DEFINES[@]}" "${INCLUDES[@]}" mayhem/harnesses/openrgb_selftest.cpp \
  "$TEST_OUT/libopenrgb_core.a" "${LIBS[@]}" -o "$TEST_OUT/openrgb_selftest"
echo "build.sh: done"
