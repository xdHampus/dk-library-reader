// Internal: raw API JSON -> the normalized shapes documented in biblo.h.
#pragma once
#include <cstdint>
#include <string>

#include "biblo/biblo.h"

namespace biblo::detail {

std::string formatOf(const json& materialType);     // "ebook" | "audiobook" | "podcast" | "other"
int64_t parseTime(const std::string& iso8601);      // 0 when unparseable
std::string isoTime(int64_t unixSeconds);           // UTC, "2026-11-18T10:00:00Z"

json workLight(const json& w);                      // WorkLightDto -> Work
json workFull(const json& w, const json& statusList);  // WorkDto (+ material-type-status) -> Work
json loan(const json& l);                           // LoanDto -> Loan
json reservation(const json& r);                    // ReservationItemDto -> Reservation
json agency(const json& a);                         // AgencyDto -> Agency
json works(const json& arr);                        // [WorkLightDto] -> [Work]

// Safe accessors: absent and null read the same, as the API treats them.
std::string str(const json& j, const char* key);
bool flag(const json& j, const char* key);

}  // namespace biblo::detail
