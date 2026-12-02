#include "orientation.h"

#include <M5Unified.hpp>
#include <algorithm>
#include <cmath>
#include "esp_log.h"

namespace orientation {
namespace {
constexpr char tag[] = "orientation";
// In-plane gravity below this many g means the page lies too flat to choose a side.
constexpr float minimumTilt = 0.5f;
// The minor axis must stay below tan(31°) of the major axis to accept a pose.
constexpr float axisRatio = 0.6f;
constexpr int steadyPolls = 5;

m5::IMU_Class imu;
bool ready;
EpdRotation candidate = EPD_ROT_INVERTED_PORTRAIT;
int votes;

// Map the measured up vector to an epdiy rotation. The reader's default
// portrait frame has x to the right and y down.
//
// M5Unified does not remap the PaperS3 BMI270, and the chip sits a quarter turn
// from the screen: accelerometer +x points up the default portrait page and +y
// points to its right. Readers that rotate M5GFX by this IMU agree: +x selects
// M5GFX rotation 0, which is epdiy's inverted portrait, and +y selects rotation 1,
// which is epdiy's landscape.
bool classify(float ax, float ay, EpdRotation &pose) {
    const float upX = ay, upY = -ax;
    const float horizontal = std::fabs(upX), vertical = std::fabs(upY);
    if (std::max(horizontal, vertical) < minimumTilt) return false;
    if (vertical >= horizontal) {
        if (horizontal > axisRatio * vertical) return false;
        pose = upY < 0 ? EPD_ROT_INVERTED_PORTRAIT : EPD_ROT_PORTRAIT;
    } else {
        if (vertical > axisRatio * horizontal) return false;
        pose = upX > 0 ? EPD_ROT_LANDSCAPE : EPD_ROT_INVERTED_LANDSCAPE;
    }
    return true;
}
}

bool begin() {
    // GT911 initialization already configured I2C port 1 on GPIO41/42.
    m5::In_I2C.setPort(I2C_NUM_1, GPIO_NUM_41, GPIO_NUM_42);
    ready = imu.begin(&m5::In_I2C, m5::board_t::board_M5PaperS3);
    if (!ready) ESP_LOGW(tag, "IMU not found; keeping the default orientation");
    return ready;
}

bool read(EpdRotation &pose) {
    float ax, ay, az;
    if (!ready || !imu.getAccel(&ax, &ay, &az)) return false;
    const bool steady = classify(ax, ay, pose);
    if (steady && pose != candidate) {
        ESP_LOGI(tag, "pose %d ax=%.2f ay=%.2f az=%.2f", static_cast<int>(pose), ax, ay, az);
    }
    return steady;
}

bool changed(EpdRotation current, EpdRotation &next) {
    EpdRotation pose;
    if (!read(pose)) {
        votes = 0;
        return false;
    }
    if (pose != candidate) {
        candidate = pose;
        votes = 1;
        return false;
    }
    if (pose == current || ++votes < steadyPolls) return false;
    next = pose;
    return true;
}
}
