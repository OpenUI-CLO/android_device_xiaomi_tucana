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

#include <algorithm>
#include <cstdint>
#include <utility>
#include <vector>

namespace openui::bluetooth {

// In-band sleep of the QCA controllers (SIBS), as drivers/bluetooth/hci_qca.c of the kernel. Each
// side says when it stops sending and wakes the other one before it sends again. With both sides
// asleep the UART clock goes off, and with it the wakeup source that keeps the SoC out of suspend.
// The caller serializes the calls.
class InBandSleep {
  public:
    static constexpr uint8_t kWakeAck = 0xFC;
    static constexpr uint8_t kWakeInd = 0xFD;
    static constexpr uint8_t kSleepInd = 0xFE;
    static constexpr int64_t kTxIdleMs = 500;
    static constexpr int64_t kWakeRetryMs = 100;
    static constexpr int kWakeRetries = 20;

    class Link {
      public:
        virtual ~Link() = default;
        virtual bool write(const uint8_t* data, size_t len) = 0;
        // Off is called after the last write and has to wait until it is out.
        virtual void setClock(bool on) = 0;
    };

    explicit InBandSleep(Link* link) : mLink(link) {}

    static bool isSleepByte(uint8_t b) {
        return b == kWakeAck || b == kWakeInd || b == kSleepInd;
    }

    // The clock has to be on. It stays on until the first exchange.
    void reset() {
        mTx = Tx::ASLEEP;
        mRxAwake = false;
        mClockOn = true;
        mQueue.clear();
    }

    // Sends the frame now, or after the controller wakes up.
    bool send(std::vector<uint8_t> frame, int64_t nowMs) {
        if (mTx == Tx::AWAKE) {
            mLastTxMs = nowMs;
            return mLink->write(frame.data(), frame.size());
        }
        mQueue.push_back(std::move(frame));
        if (mTx == Tx::WAKING) return true;
        mTx = Tx::WAKING;
        mRetries = 0;
        updateClock();
        return sendWakeInd(nowMs);
    }

    // One of the three bytes above, received between two packets.
    bool onSleepByte(uint8_t b, int64_t nowMs) {
        if (b == kWakeInd) {
            mRxAwake = true;
            updateClock();
            // Always, because the controller repeats it until it gets the answer.
            return writeByte(kWakeAck);
        }
        if (b == kSleepInd) {
            mRxAwake = false;
            updateClock();
            return true;
        }
        if (mTx != Tx::WAKING) return true;
        mTx = Tx::AWAKE;
        mLastTxMs = nowMs;
        std::vector<std::vector<uint8_t>> queue;
        queue.swap(mQueue);
        for (const auto& f : queue) {
            if (!mLink->write(f.data(), f.size())) return false;
        }
        return true;
    }

    // Time until onTimer() has work, or -1.
    int timeoutMs(int64_t nowMs) const {
        if (mTx == Tx::ASLEEP) return -1;
        const int64_t at =
                mTx == Tx::WAKING ? mLastWakeMs + kWakeRetryMs : mLastTxMs + kTxIdleMs;
        return static_cast<int>(std::max<int64_t>(at - nowMs, 0));
    }

    // Returns false if the controller does not wake up or the link fails.
    bool onTimer(int64_t nowMs) {
        if (timeoutMs(nowMs) != 0) return true;
        if (mTx == Tx::WAKING) {
            return ++mRetries <= kWakeRetries && sendWakeInd(nowMs);
        }
        const bool ok = writeByte(kSleepInd);
        mTx = Tx::ASLEEP;
        updateClock();
        return ok;
    }

    bool waking() const { return mTx == Tx::WAKING; }
    bool clockOn() const { return mClockOn; }

  private:
    enum class Tx { ASLEEP, WAKING, AWAKE };

    bool writeByte(uint8_t b) { return mLink->write(&b, 1); }

    bool sendWakeInd(int64_t nowMs) {
        mLastWakeMs = nowMs;
        return writeByte(kWakeInd);
    }

    void updateClock() {
        const bool on = mTx != Tx::ASLEEP || mRxAwake;
        if (on == mClockOn) return;
        mClockOn = on;
        mLink->setClock(on);
    }

    Link* const mLink;
    Tx mTx = Tx::ASLEEP;
    bool mRxAwake = false;
    bool mClockOn = true;
    int mRetries = 0;
    int64_t mLastTxMs = 0;
    int64_t mLastWakeMs = 0;
    std::vector<std::vector<uint8_t>> mQueue;
};

}  // namespace openui::bluetooth
