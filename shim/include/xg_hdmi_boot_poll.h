// SPDX-License-Identifier: BSD-2-Clause
#pragma once
namespace XgHdmiBootPoll {
constexpr unsigned FastWindowMs=15000;
constexpr unsigned DualFastWindowMs=90000;
constexpr unsigned FastSleepMs=2;
constexpr unsigned LegacySleepMs=100;
constexpr unsigned LegacyPollsUsed=FastWindowMs/LegacySleepMs;
inline bool enabled(unsigned hdmi,unsigned boot){return hdmi==1&&boot==1;}
inline unsigned window(unsigned dual,unsigned nvaccel){return dual==1&&nvaccel==1?DualFastWindowMs:FastWindowMs;}
inline unsigned slowPollsUsed(unsigned windowMs){return windowMs/LegacySleepMs;}
inline bool fast(unsigned start,unsigned now,unsigned windowMs=FastWindowMs){return (now-start)<windowMs;}
}
