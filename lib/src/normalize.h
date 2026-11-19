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

// Safe accessors. The API omits optional fields, sends null for them, and
// occasionally changes a field's type; none of that may fail an operation.
// Each returns the default when `j` is not an object, the key is absent, or
// the value has another type.
std::string str(const json& j, const char* key);
bool flag(const json& j, const char* key);                 // true only for a JSON true
bool flagOr(const json& j, const char* key, bool dflt);
const json& field(const json& j, const char* key);         // any type; null when absent
json obj(const json& j, const char* key);                  // {} unless an object
json arr(const json& j, const char* key);                  // [] unless an array
int64_t num(const json& j, const char* key, int64_t dflt); // integers, floats truncated, numeric strings
double real(const json& j, const char* key, double dflt);  // numbers and numeric strings

std::string cleanName(std::string name);            // "Name (f. 1972-02-05)" -> "Name"

}  // namespace biblo::detail
