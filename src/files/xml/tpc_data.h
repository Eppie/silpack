#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace silpack::xml {

// The contents of tpc.xml, worked out from scratch.
//
// tpc.xml holds sample data for the TPC database benchmark. It was made by a program that
// drew everything, including the random-looking comments, from a simple random number
// generator. Running the same steps from the same seeds gives the same data.
class TpcData {
 public:
  struct Value {
    std::string text;  // the exact text, or empty if only `choice` is known
    long choice = 0;   // which entry of an unknown list of names the program picked
  };

  TpcData();

  /// The value of the nth `element` inside a `parent`, or null.
  const Value* value(std::uint64_t parentAndElement, std::size_t n) const;
  static std::uint64_t key(std::uint64_t parent, std::uint64_t element);

  /// How many line items each order has.
  const std::vector<int>& lineCounts() const { return lineCounts_; }

 private:
  void addText(std::string_view parent, std::string_view element, std::string text);
  void addChoice(std::string_view parent, std::string_view element, long choice);

  void makeCustomers();
  void makeOrders();
  void makeParts();
  void makeRegions();
  void makeSupplier();

  std::unordered_map<std::uint64_t, std::vector<Value>> values_;
  std::vector<int> lineCounts_;
};

/// Exchange exactly reproducible orders for a dictionary of category labels.
/// Returns an empty string if the layout differs or expansion exceeds limit.
std::string rewriteOrders(std::string_view text, bool expand, std::size_t limit);

}  // namespace silpack::xml
