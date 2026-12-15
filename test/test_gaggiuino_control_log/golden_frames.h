#pragma once

// Single source of truth for cross-language (C++ Unity + Python unittest) golden frames.
// Parsed directly by test/test_gaggiuino_control_log.py.
// Legacy 48-byte V1 record, still decoded by the PC tool for older logs.
inline constexpr const char *kGoldenC1 =
    "@C1 AQEAAAcAAAACAAAAeFY0EioAAABoQtJBAABQQAAASEAAANBAAAAQQAAAmEAAAMC/AAAWQgElAgMBADMfZOWZWw==";
// Current firmware format: 52-byte V2 record with sample ages.
inline constexpr const char *kGoldenC2 =
    "@C2 AgEAAAcAAAACAAAAeFY0EioAAABoQtJBAABQQAAASEAAANBAAAAQQAAAmEAAAMC/AAAWQgElAgMBADOfHCWwBM3SOlo=";
inline constexpr const char *kGoldenCE1 =
    "@CE1 AQAAAAcAAAAKAAAAKgAAAAIAAAABAAAAgAAAANb0jMk=";
