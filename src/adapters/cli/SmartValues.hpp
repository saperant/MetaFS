#pragma once

#include "core/entities/Json.hpp"

#include <string>

namespace metafs {

// Smart value parsing for mfind/mmeta (docs/spec/quickreference.md):
//   10MB / 1.5GB ...        storage sizes (1024^n)
//   5K / 2.5M ...           large numbers (1000^n)
//   15.6%                   percent (0.156)
//   2014, 2014/04, 2014/04/20, YYYY/MM/DD HH:MM[:SS], 50BC, 120AD (dates)
//   10d ago / 3wks ahead    relative timing
//   2hr, 5mins              time duration
//   15cm / 3km / 12mi       distances (meters)
// Returns Json number (double) or string if not recognized.
Json parseSmartValue(const std::string& text);

// Parse a smart expression: "~x" (about, +/-15%) and "a..b" (range).
// Produces an MQL query object for the given key: e.g. {"size": {"$gte": a,
// "$lte": b}} or {"size": {"$gte": lo, "$lte": hi}} for ~x.
Json smartExpressionQuery(const std::string& key, const std::string& expr);

// Build an MQL query from an mfind-style term: "key:value", "key:>value",
// "key:!=value", "key:/regex/i", "key:a..b", "key:~x", or bare "term"
// (searched over name / tags / fts handled by the caller).
Json termToQuery(const std::string& term);

// Parse "2014" -> 1404067200 style date to epoch seconds (half-year/half-
// month/half-day completion per spec §3.2.4.1). Returns false if not a date.
bool parseAbsoluteDate(const std::string& text, double& epochOut);

// Parse "10d ago" / "3hrs ahead" to epoch seconds. Returns false if not
// relative timing.
bool parseRelativeDate(const std::string& text, double& epochOut);

// Parse duration ("2hr", "5mins", "150ms") to seconds.
bool parseDuration(const std::string& text, double& secondsOut);

// Parse storage size ("10MB") to bytes.
bool parseStorageSize(const std::string& text, double& bytesOut);

// Parse large number ("5M") to a plain number.
bool parseLargeNumber(const std::string& text, double& out);

// Parse distance ("15cm") to meters.
bool parseDistance(const std::string& text, double& metersOut);

// Format an epoch time like the upstream pretty format YYYY/MM/DD HH:MM:SS.
std::string formatEpoch(double epoch);

} // namespace metafs
