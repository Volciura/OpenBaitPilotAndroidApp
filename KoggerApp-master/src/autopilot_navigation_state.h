#pragma once
#include "obp_mavlink.h"
#include <cmath>

// Only the dedicated OpenBaitPilot live channel uses this clock. Logged frames
// and other navigation sources retain their existing playback semantics.
class AutopilotNavigationState {
public:
    static constexpr uint32_t timeoutMs = 3000;
    void reset() { *this = {}; }
    void tick(uint32_t now) {
        transport = transport && uint32_t(now - transportAt_) < timeoutMs;
        gps_ = gps_ && uint32_t(now - gpsAt_) < timeoutMs;
        position = position && transport && gps_ && uint32_t(now - positionAt_) < timeoutMs;
        speed = position && motion_;
        heading = heading && transport && uint32_t(now - headingAt_) < timeoutMs;
    }
    // Input has already passed MAVLink CRC and sender checks. A false result
    // suppresses unusable/replayed live position or attitude, not logged history.
    bool feed(const uint8_t *frame, uint32_t now) {
        tick(now);
        const uint32_t id = uint32_t(frame[7]) | uint32_t(frame[8]) << 8 | uint32_t(frame[9]) << 16;
        const uint8_t length = frame[1];
        uint8_t data[30] = {};
        memcpy(data, frame + 10, length < sizeof(data) ? length : sizeof(data));
        if (id == 0 && length < 9) return false;
        if (id == 24 && length < 29) return false;
        if ((id == 33 || id == 30) && length < 1) return false;
        transport = true; transportAt_ = now;
        if (id == 24) {
            gps_ = data[28] >= 2 && data[28] <= 8;
            gpsAt_ = now;
            motion_ = obp_u16(data + 24) != UINT16_MAX;
            if (!gps_) position = false;
            speed = position && motion_;
        } else if (id == 33) {
            const uint32_t stamp = obp_u32(data);
            const int32_t lat = int32_t(obp_u32(data + 4)), lon = int32_t(obp_u32(data + 8));
            if (!gps_ || lat < -900000000 || lat > 900000000 || lon < -1800000000 || lon > 1800000000 ||
                (positionSeen_ && int32_t(stamp - positionStamp_) <= 0)) return false;
            positionSeen_ = position = true; positionStamp_ = stamp; positionAt_ = now;
            speed = motion_;
        } else if (id == 30) {
            const uint32_t stamp = obp_u32(data);
            float roll, pitch, yaw;
            memcpy(&roll, data + 4, 4); memcpy(&pitch, data + 8, 4); memcpy(&yaw, data + 12, 4);
            if (!std::isfinite(roll) || !std::isfinite(pitch) || !std::isfinite(yaw) ||
                (headingSeen_ && int32_t(stamp - headingStamp_) <= 0)) return false;
            headingSeen_ = heading = true; headingStamp_ = stamp; headingAt_ = now;
        }
        return true;
    }
    bool transport = false, position = false, speed = false, heading = false;
private:
    bool gps_ = false, motion_ = false, positionSeen_ = false, headingSeen_ = false;
    uint32_t transportAt_ = 0, gpsAt_ = 0, positionAt_ = 0, headingAt_ = 0;
    uint32_t positionStamp_ = 0, headingStamp_ = 0;
};

// Freshness gates current values only. Ownership is replaced by each real
// sample, so an OBP disconnect cannot invalidate another receiver or a log.
struct LiveNavigationSources {
    bool positionAutopilot = false, headingAutopilot = false;
    bool positionFresh = false, speedFresh = false, headingFresh = false;
    bool headingForAutopilot = false;
    void positionReceived(bool autopilot) {
        if (autopilot && !positionAutopilot) headingForAutopilot = headingAutopilot && headingFresh;
        positionAutopilot = autopilot;
    }
    void headingReceived(bool autopilot) {
        headingAutopilot = autopilot; headingForAutopilot = true;
    }
    void update(bool position, bool speed, bool heading) {
        positionFresh = position; speedFresh = speed; headingFresh = heading;
        if (positionAutopilot && !position) headingForAutopilot = false;
        if (headingAutopilot && heading) headingForAutopilot = true;
    }
    bool positionStale() const { return positionAutopilot && !positionFresh; }
    bool speedStale() const { return positionAutopilot && !speedFresh; }
    bool headingStale() const {
        return (headingAutopilot && !headingFresh) || (positionAutopilot && !headingForAutopilot);
    }
    bool arrowStale() const {
        return positionStale() || headingStale();
    }
};
