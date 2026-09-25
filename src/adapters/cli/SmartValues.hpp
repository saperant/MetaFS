#pragma once

#include "core/entities/Json.hpp"

#include <string>
#include <vector>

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

// Parse a smart value on a date-typed key (*time/*date): absolute dates
// ("2015", "2015/04", "50BC"), relative timing ("2dy ago"), falling back
// to the generic smart value otherwise. Used by mmeta for --otime and by
// termToQuery for date keys.
Json parseSmartDateValue(const std::string& text);

// Parse a smart expression: "~x" (about, +/-15%, or a meaningful window on
// date keys) and "a..b" (range; whole-unit expansion for date keys, spec
// 3.2.2.3). Produces an MQL query object for the given key: e.g.
// {"size": {"$gte": a, "$lte": b}} or {"ctime": {"$gte": lo, "$lt": hi}}.
Json smartExpressionQuery(const std::string& key, const std::string& expr);

// Build an MQL query from an mfind-style term: "key:value", "key:>value",
// "key:!=value", "key:/regex/i", "key:a..b", "key:~x", or bare "term"
// (searched over name / tags / fts handled by the caller).
Json termToQuery(const std::string& term);

// Combine several mfind-style terms into one AND query (spec 3.2.2: two
// independent queries are combined with AND). "fts:<word>" terms are not
// expressible in the metadata query; they are collected into ftsTerms so
// the caller intersects the full-text results with the query results.
// Returns a null Json when no metadata terms remain (fts-only search).
Json termsToQuery(const std::vector<std::string>& terms,
                  std::vector<std::string>& ftsTerms);

// Parse "2014" -> 1404067200 style date to epoch seconds (half-year/half-
// month/half-day completion per spec 3.2.4.1). Returns false if not a date.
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
