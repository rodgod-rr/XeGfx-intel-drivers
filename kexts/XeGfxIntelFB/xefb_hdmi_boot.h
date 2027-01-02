// SPDX-License-Identifier: BSD-2-Clause
// Local V52A: one-shot early preparation. Never write link or activate here.
#pragma once
namespace XeHdmiBoot {
enum Result : unsigned { Disabled, Waiting, Ready, Queued, ManualOrDone, Terminal, Expired };
enum Action : unsigned { Wait, Prepare, Stop };
constexpr unsigned MaxPolls=160;
inline Action decide(bool opt,bool stopping,bool idle,unsigned step,bool resident,
                     bool hardware,bool edid,unsigned polls) {
    if(!opt||stopping||!idle||step||polls>=MaxPolls)return Stop;
    if(!resident||!hardware||!edid)return Wait;
    return Prepare;
}
}
