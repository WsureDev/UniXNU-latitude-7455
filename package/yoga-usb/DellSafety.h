// SPDX-License-Identifier: MIT
#pragma once

// Latitude 7455 runtime safeguards. All values below preserve the existing
// DellSensors / DellBench / DellGeni / DellEc policy. They are software
// settings inherited from the driver. DC = tenths of a degree C,
// Ms = milliseconds, Us = microseconds. No desktop or Setup time limit here.
namespace Thena {
// 099c7a2, following Snapshot 1394. Keep the sustained guard above the Dell
// TZ98._AC0 fan trip (65.85 C). Both guards apply to the hottest TSENS point.
constexpr unsigned limitDC = 800;     // 80 C, immediate before monitoring.
constexpr unsigned emergencyDC = 850; // 85 C, immediate even on the desktop.

namespace Safety {
// Existing YogaBootLog atomic row contract, bytes including both newlines
// and excluding the terminating NUL. Longer WLAN rows are still exported
// whole via sysctl, with an explicit diagnostic in the external boot log.
constexpr unsigned bootRowBytes = 512;

// Latitude 7455 PCI segment 4. Win32_PnPAllocatedResource reports this
// exact inclusive byte range on both the FastConnect 7800 and its bridge.
// Snapshot 6581 confirms the 64-bit PCI BAR. A changed allocation prevents
// the transaction. Use only outbound slot 0 (the tested X1EWifiProbe W3
// slot), only when idle and with no decoder overlapping this allocation.
// Keep both bus masters off, never write to the root bridge or the BAR.
// The only readable BAR page contains the MHI control registers. Untrusted
// device offsets cannot select another page or extend this mapping.
namespace Wifi {
constexpr unsigned barFirst=0x7c400000, barLast=0x7c5fffff;
constexpr unsigned outboundSlot=0;
constexpr unsigned registerBytes=4096; // One hardware page on this 4 KiB port.
}

// DellSensors / DellBench. A failed MMIO or malformed reading still stops
// immediately. Only soft misses and sustained heat use the desktop streak.
constexpr unsigned guardPeriodMs = 200;       // Pause between desktop checks.
constexpr unsigned guardFailures = 3;         // Consecutive failed checks to stop.
constexpr unsigned sensorMinDC = 50;          // Accept a valid point from 5 C.
constexpr unsigned sensorMaxDC = 1500;        // Reject implausible codes above 150 C.
constexpr unsigned scanRounds = 3;            // Initial scan plus two missing-point passes.
constexpr unsigned scanWindowUs = 5000;       // Entire 50-point acquisition, including sleeps.
constexpr unsigned retrySleepMs = 1;          // Pause before each scheduled retry.
constexpr unsigned invalidRereads = 2;        // Extra desktop reads during a VALID transition.
constexpr unsigned sampleFreshUs = 2 * guardPeriodMs * 1000; // Two periods (400 ms), inclusive.

// DellBench pad polling. Renew only on accepted activity after the first copy.
constexpr unsigned normalPollMs = 8;          // Ordinary HID poll sleep.
constexpr unsigned fastPollMs = 4;            // Short sleep while cool and active.
constexpr unsigned fastPollCount = 3;         // Short sleeps per activity renewal.
constexpr unsigned fastPollCeilingDC = 610;  // Disable at 61 C, including the current reading.

// DellBench display pacing. Each row gives the entry temperature (DC), active
// divisor of the 60 Hz software tick and minimum idle submit interval (us).
// Keep the original rounded-up idle intervals and the slowest fallback when
// a complete temperature sample is missing or stale.
struct DisplayBand { unsigned fromDC, divisor, idleUs; };
constexpr DisplayBand displayBase = {  0,  2,  66667}; // Below 55 C.
constexpr DisplayBand display1    = {550,  3,  83334}; // 55 C.
constexpr DisplayBand display2    = {580,  4, 125000}; // 58 C.
constexpr DisplayBand display3    = {600,  6, 200000}; // 60 C.
constexpr DisplayBand display4    = {620, 12, 200000}; // 62 C and stale fallback.
constexpr unsigned tickHz = 60;               // Software tick rate in Hz.
constexpr unsigned coolMarginDC = 20;         // Drop one band at least 2 C below its entry.
constexpr unsigned coolSamples = 5;           // Consecutive cool samples required.
constexpr unsigned interactiveUs = 400000;    // Apply idle pacing 400 ms after activity.

constexpr DisplayBand displayForBand(unsigned band) {
    return band>=4 ? display4 : band==3 ? display3 : band==2 ? display2 :
           band==1 ? display1 : displayBase;
}

// DellBench root READ(10) data phase. Each row pairs the entry temperature
// (DC) with the existing interval hint (us) for the hotter of two samples.
struct ReadBand { unsigned fromDC, intervalUs; };
constexpr ReadBand readBase = {  0,  125}; // Below 58 C.
constexpr ReadBand read1    = {580,  250}; // From 58 C.
constexpr ReadBand read2    = {610,  500}; // From 61 C.
constexpr ReadBand read3    = {630, 1000}; // From 63 C.
constexpr unsigned rootIntervalUs(unsigned dc) {
    return dc>=read3.fromDC ? read3.intervalUs : dc>=read2.fromDC ? read2.intervalUs :
           dc>=read1.fromDC ? read1.intervalUs : readBase.intervalUs;
}

// DellBench HID power/reset sequence. Retain both checks for a stuck device.
constexpr unsigned powerOnMs = 60;           // Settle after SET_POWER(ON).
constexpr unsigned resetPollMs = 5;          // Pause between reset acknowledgement reads.
constexpr unsigned resetWindowUs = 650000;   // Wall-clock window for reset acknowledgement.
constexpr unsigned resetPolls = resetWindowUs / (resetPollMs * 1000); // 130 polls.
constexpr unsigned resetGuardPolls = 20;     // Check TSENS every 20 polls (100 ms of sleeps).

// DellGeni (HID on SE0) and DellEc (EC on SE5). Poll budgets count register
// checks. Nominal waits exclude MMIO and scheduling, as in the original loops.
constexpr unsigned clockSettleUs = 50;       // GCC vote to branch-state check.
constexpr unsigned pollDelayUs = 10;         // Spacing for GENI status polls.
constexpr unsigned recoveryStages = 2;       // One CANCEL followed by one ABORT if still active.
constexpr unsigned recoveryPolls = 100;      // Per control, 1 ms nominal.
constexpr unsigned hidTxPolls = 350;         // SE0 command TX, 3.5 ms nominal.
constexpr unsigned hidRxPolls = 800;         // SE0 short RX, 8 ms nominal.
constexpr unsigned hidReportPolls = 4000;    // SE0 long RX, 40 ms (676 B takes ~15.3 ms at 400 kHz).
constexpr unsigned ecPhasePolls = 500;       // Each SE5 STMP or RFAN phase, 5 ms nominal.
constexpr unsigned ecDrainPolls = 32;        // SE5 final idle/IRQ drain, 320 us nominal.
constexpr unsigned ecStretchPolls = 16;      // RFAN stretched TX to repeated start, 160 us nominal.

// Inherited eligibility checks for firmware-configured GENI engines. Keep
// the exact allowed SE5 timing tuples and register encodings in DellEc.h.
constexpr unsigned fifoMinWords = 16;        // Smallest accepted FIFO depth in words.
constexpr unsigned fifoMaxWords = 64;        // Largest accepted FIFO depth in words.
constexpr unsigned minCycleTicks = 16;       // Both engines, divided clock ticks per SCL cycle.
constexpr unsigned hidMinSourceTicks = 42;   // SE0 minimum divider * cycle, TCXO ticks.
constexpr unsigned ecMinHighTicks = 3;       // SE5 SCL high time in divided ticks.
constexpr unsigned ecMinLowTicks = 5;        // SE5 SCL low time in divided ticks.
constexpr unsigned ecOverheadTicks = 2;      // SE5 ticks reserved beyond high + low.
constexpr unsigned ecMinSourceTicks = 174;   // SE5 minimum divider * cycle, TCXO ticks.
constexpr unsigned ecMaxSourceTicks = 214;   // SE5 maximum divider * cycle, TCXO ticks.

// DellEc / DellBench. Preserve the 1 Hz EC worker and channel isolation.
constexpr unsigned ecPeriodMs = 1000;        // Wait one second from completion, no catch-up.
constexpr unsigned ecPeriodUs = ecPeriodMs * 1000; // Same interval for the monotonic clock.
constexpr unsigned ecFrameGapUs = 1000;      // 1 ms between EC commands.
constexpr unsigned fanFreshUs = 2 * ecPeriodUs; // RFAN valid through two periods (2 s).
constexpr unsigned fanMaxRpm = 12000;        // Existing RFAN plausibility ceiling in RPM.
constexpr unsigned ecBusyCount = 3;          // Consecutive occupied results to stop SE5.
constexpr unsigned stmpFailures = 5;         // Invalid primary STMP results to disable it.
constexpr unsigned auxFailures = 3;          // Invalid results to isolate one auxiliary channel.
constexpr unsigned rfanFailures = 5;         // Invalid RFAN results to disable fan reads.
constexpr unsigned stmpMinDC = 200;          // Lower STMP payload clamp, 20 C.
constexpr unsigned stmpMaxDC = 1050;         // Upper STMP payload clamp, 105 C.

// DellEc boardTempDC curve used by 8dc27b3 for auxiliary STMP channels.
// This estimates a board temperature from SoC Tj, without a thermistor read.
// Preserve integer division at each segment. All temperatures are DC.
constexpr unsigned boardMinDC = 250;          // Floor for auxiliary channels, 25 C.
constexpr unsigned boardOffsetDC = 80;        // Subtract 8 C from Tj in the low segment.
constexpr unsigned boardLowEndDC = 450;       // First Tj breakpoint, 45 C.
constexpr unsigned boardLowOutDC = boardLowEndDC - boardOffsetDC; // 37 C.
constexpr unsigned boardHighStartDC = 600;    // Second Tj breakpoint, 60 C.
constexpr unsigned boardHighOutDC = 620;      // 62 C at the second breakpoint.
constexpr unsigned boardMaxDC = 720;          // Ceiling for auxiliary channels, 72 C.
constexpr unsigned boardTempDC(unsigned socDC) {
    if (socDC<=boardLowEndDC)
        return socDC>boardMinDC+boardOffsetDC ? socDC-boardOffsetDC : boardMinDC;
    // Interpolate 37..62 C across 45..60 C (original slope 5/3).
    if (socDC<boardHighStartDC)
        return boardLowOutDC + (socDC-boardLowEndDC)*(boardHighOutDC-boardLowOutDC) /
                               (boardHighStartDC-boardLowEndDC);
    // Above 60 C the inherited estimate rises by half the Tj increase.
    const unsigned high=boardHighOutDC + (socDC-boardHighStartDC)/2u;
    return high>boardMaxDC ? boardMaxDC : high;
}
} // namespace Safety
} // namespace Thena
