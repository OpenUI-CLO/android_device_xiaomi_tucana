// Copyright (C) 2026 The OpenUI Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <mutex>
#include <string>

namespace openui::fingerprint {

// Failed attempts of each user, as ISession.aidl asks: every 5 failures lock fingerprint for 30 s,
// and 20 failures lock it until resetLockout() (PIN, pattern or password). A match clears it all.
//
// The counters are kept in a file per user, so neither a HAL restart nor a reboot clears them.
// A timed lockout found in the file starts again in full: the clock does not survive a reboot.
class LockoutTracker {
  public:
    enum class Mode { None, Timed, Permanent };

    static constexpr int kTimedThreshold = 5;
    static constexpr int kPermanentThreshold = 20;
    static constexpr int64_t kTimedMs = 30000;

    // Milliseconds of a clock that also counts while suspended.
    using Clock = std::function<int64_t()>;

    explicit LockoutTracker(Clock clock) : mClock(std::move(clock)) {}

    // Reads the state of a user the first time it is seen.
    void load(int32_t userId, const std::string& path);

    // Counts a finger that was compared and did not match. Returns the resulting mode.
    Mode addFailure(int32_t userId);

    // After a match or a verified device credential.
    void reset(int32_t userId);

    // A timed lockout lasts until takeExpired() reports its end; leftMs may reach 0 before that.
    Mode getMode(int32_t userId, int64_t* leftMs = nullptr);

    // True once per timed lockout, when its time is over. The caller must tell the framework,
    // which has no timer of its own.
    bool takeExpired(int32_t userId);

  private:
    struct State {
        std::string path;
        int total = 0;   // since the last match or credential
        int recent = 0;  // since the last timed lockout
        int64_t lockedAtMs = 0;
    };

    static Mode modeOf(const State& s);
    int64_t leftMsLocked(const State& s);
    void storeLocked(const State& s);

    std::mutex mLock;
    Clock mClock;
    std::map<int32_t, State> mStates;
};

}  // namespace openui::fingerprint
