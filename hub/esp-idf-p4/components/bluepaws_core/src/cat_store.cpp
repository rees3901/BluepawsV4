#include "bluepaws/cat_store.h"

#include <cstring>

namespace bluepaws {

CatRecord *CatStore::find(uint16_t device_id) {
    for (std::size_t i = 0; i < count_; ++i) {
        if (cats_[i].device_id == device_id) return &cats_[i];
    }
    return nullptr;
}

const CatRecord *CatStore::find(uint16_t device_id) const {
    for (std::size_t i = 0; i < count_; ++i) {
        if (cats_[i].device_id == device_id) return &cats_[i];
    }
    return nullptr;
}

CatRecord *CatStore::at(std::size_t index) {
    return index < count_ ? &cats_[index] : nullptr;
}

const CatRecord *CatStore::at(std::size_t index) const {
    return index < count_ ? &cats_[index] : nullptr;
}

ApplyResult CatStore::apply(const CatTelemetry &telemetry) {
    if (telemetry.device_id == 0) return ApplyResult::InvalidDevice;

    CatRecord *record = find(telemetry.device_id);
    ApplyResult result = ApplyResult::Updated;
    if (record == nullptr) {
        if (count_ == cats_.size()) return ApplyResult::CapacityReached;
        record = &cats_[count_++];
        *record = {};
        record->device_id = telemetry.device_id;
        result = ApplyResult::Added;
    } else if (telemetry.payload_v3 && record->has_radio_sequence) {
        // One monotonic 16-bit sequence per source, independent of GNSS time.
        const auto delta = uint16_t(telemetry.sequence - record->radio_sequence);
        if (!delta || delta >= 0x8000) return ApplyResult::IgnoredStale;
    } else if (!telemetry.payload_v3) {
        if (record->has_radio_sequence &&
            telemetry.observed_at < record->last_position_observed_at)
            return ApplyResult::IgnoredStale;
        const auto &current = record->latest;
        const bool older = telemetry.observed_at < current.observed_at;
        const bool same_time_older_revision =
            telemetry.observed_at == current.observed_at &&
            telemetry.revision < current.revision;
        const bool same_time_same_revision_older_sequence =
            telemetry.observed_at == current.observed_at &&
            telemetry.revision == current.revision &&
            telemetry.sequence <= current.sequence;
        if (older || same_time_older_revision || same_time_same_revision_older_sequence) {
            return ApplyResult::IgnoredStale;
        }
    }

    if (telemetry.payload_v3) {
        record->has_radio_sequence = true;
        record->radio_sequence = uint16_t(telemetry.sequence);
        // A delayed RF sample must not replace a newer cloud snapshot.
        if (record->latest.source == TelemetrySource::Cloud &&
            telemetry.observed_at < record->latest.observed_at)
            return ApplyResult::IgnoredStale;
    }
    // Check-ins can update contact and power without advancing the fix.
    record->latest = telemetry;
    if (telemetry.position_valid && (!record->has_position ||
        telemetry.observed_at >= record->last_position_observed_at)) {
        record->last_valid_latitude_e7 = telemetry.latitude_e7;
        record->last_valid_longitude_e7 = telemetry.longitude_e7;
        record->last_position_observed_at = telemetry.observed_at;
        record->has_position = true;
    }
    return result;
}

bool CatStore::setAppearance(uint16_t device_id, const char *emoji,
                             const char *marker_colour, bool photo_available) {
    CatRecord *record = find(device_id);
    if (record == nullptr) return false;
    if (emoji != nullptr) {
        std::strncpy(record->appearance.emoji, emoji,
                     sizeof(record->appearance.emoji) - 1);
        record->appearance.emoji[sizeof(record->appearance.emoji) - 1] = '\0';
    }
    if (marker_colour != nullptr) {
        std::strncpy(record->appearance.marker_colour, marker_colour,
                     sizeof(record->appearance.marker_colour) - 1);
        record->appearance.marker_colour[
            sizeof(record->appearance.marker_colour) - 1] = '\0';
    }
    record->appearance.photo_available = photo_available;
    return true;
}

bool CatStore::setName(uint16_t device_id, const char *name) {
    CatRecord *record = find(device_id);
    if (record == nullptr || name == nullptr) return false;
    std::strncpy(record->name, name, sizeof(record->name) - 1);
    record->name[sizeof(record->name) - 1] = '\0';
    return true;
}

void CatStore::clear() {
    cats_ = {};
    count_ = 0;
}

}  // namespace bluepaws
