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

#define LOG_TAG "OpenUIFingerprint"

#include "LockoutTracker.h"

#include "AtomicFile.h"

#include <errno.h>
#include <log/log.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace openui::fingerprint {

void LockoutTracker::load(int32_t userId, const std::string& path) {
    std::lock_guard<std::mutex> lock(mLock);
    auto [it, isNew] = mStates.try_emplace(userId);
    if (!isNew) return;
    State& s = it->second;
    s.path = path;

    FILE* f = std::fopen(path.c_str(), "re");
    if (!f) {
        if (errno == ENOENT) return;  // no failures so far
        ALOGE("Cannot open the lockout state of user %d: %s", userId, strerror(errno));
        s.total = kPermanentThreshold;  // ask for the credential, which clears it
        return;
    }
    int total = 0;
    int recent = 0;
    if (std::fscanf(f, "%d %d", &total, &recent) == 2 && total >= 0 && recent >= 0) {
        s.total = total;
        s.recent = recent;
    } else {
        ALOGE("Lockout state of user %d is not readable", userId);
        s.total = kPermanentThreshold;
    }
    std::fclose(f);
    s.lockedAtMs = mClock();
}

LockoutTracker::Mode LockoutTracker::addFailure(int32_t userId) {
    std::lock_guard<std::mutex> lock(mLock);
    State& s = mStates[userId];
    const Mode before = modeOf(s);
    s.total = std::min(s.total + 1, kPermanentThreshold);
    if (before == Mode::None && ++s.recent >= kTimedThreshold) {
        s.lockedAtMs = mClock();
    }
    storeLocked(s);
    return modeOf(s);
}

void LockoutTracker::reset(int32_t userId) {
    std::lock_guard<std::mutex> lock(mLock);
    State& s = mStates[userId];
    if (s.total == 0 && s.recent == 0) return;
    s.total = 0;
    s.recent = 0;
    storeLocked(s);
}

LockoutTracker::Mode LockoutTracker::getMode(int32_t userId, int64_t* leftMs) {
    std::lock_guard<std::mutex> lock(mLock);
    const State& s = mStates[userId];
    if (leftMs) *leftMs = leftMsLocked(s);
    return modeOf(s);
}

bool LockoutTracker::takeExpired(int32_t userId) {
    std::lock_guard<std::mutex> lock(mLock);
    State& s = mStates[userId];
    if (modeOf(s) != Mode::Timed || leftMsLocked(s) > 0) return false;
    s.recent = 0;
    storeLocked(s);
    return true;
}

LockoutTracker::Mode LockoutTracker::modeOf(const State& s) {
    if (s.total >= kPermanentThreshold) return Mode::Permanent;
    return s.recent >= kTimedThreshold ? Mode::Timed : Mode::None;
}

int64_t LockoutTracker::leftMsLocked(const State& s) {
    if (modeOf(s) != Mode::Timed) return 0;
    return std::clamp<int64_t>(s.lockedAtMs + kTimedMs - mClock(), 0, kTimedMs);
}

void LockoutTracker::storeLocked(const State& s) {
    if (s.path.empty()) return;
    char buf[32];
    const int len = std::snprintf(buf, sizeof(buf), "%d %d\n", s.total, s.recent);
    const int rc = writeFileAtomic(s.path, buf, static_cast<size_t>(len));
    if (rc != 0) ALOGE("Cannot store the lockout state: %s", strerror(-rc));
}

}  // namespace openui::fingerprint
