#include "files/xml/tpc_data.h"

#include <array>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <utility>

#include "core/hash.h"

namespace silpack::xml {
namespace {

// The Lehmer generator behind all the data. Every column has its own, with its own seed.
class RandomColumn {
 public:
  explicit RandomColumn(std::uint64_t seed) : state_(seed) {}

  /// A number in [low, high].
  long number(long low, long high) {
    const double fraction = static_cast<double>(nextLcgValue()) / static_cast<double>(kModulus);
    return low + static_cast<long>(fraction * static_cast<double>(high - low + 1));
  }

  /// Between `minLength` and `maxLength` random characters.
  std::string text(long minLength, long maxLength) {
    static constexpr std::string_view kAlphabet =
        "0123456789abcdefghijklmnopqrstuvwxyz ABCDEFGHIJKLMNOPQRSTUVWXYZ,";
    const auto length = static_cast<std::size_t>(number(minLength, maxLength));
    std::string result;
    while (result.size() < length) {
      // Five characters per random number, six bits each. The original program had an
      // integer overflow that negated the number, and an octal 067 where 077 was meant.
      auto bits = static_cast<std::uint32_t>(-static_cast<std::int64_t>(nextLcgValue()));
      for (int i = 0; i < 5; ++i, bits >>= 6) result += kAlphabet[bits & 067];
    }
    result.resize(length);
    return result;
  }

 private:
  static constexpr std::uint64_t kModulus = 2147483647;  // 2^31 - 1

  std::uint64_t nextLcgValue() { return state_ = state_ * 16807 % kModulus; }

  std::uint64_t state_;
};

std::string format(const char* pattern, ...) {
  char buffer[64];
  va_list arguments;
  va_start(arguments, pattern);
  std::vsnprintf(buffer, sizeof buffer, pattern, arguments);
  va_end(arguments);
  return buffer;
}

std::string money(long cents) {
  return format("%s%ld.%02ld", cents < 0 ? "-" : "", std::labs(cents) / 100, std::labs(cents) % 100);
}

std::string date(long daysSince1992) {
  constexpr std::array<int, 12> kMonthDays = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  long day = daysSince1992;
  int year = 1992;
  const auto isLeap = [&] { return year % 4 == 0; };
  for (; day >= (isLeap() ? 366 : 365); ++year) day -= isLeap() ? 366 : 365;
  std::size_t month = 0;
  const auto monthDays = [&] { return kMonthDays[month] + (month == 1 && isLeap() ? 1 : 0); };
  for (; day >= monthDays(); ++month) day -= monthDays();
  return format("%04d-%02d-%02ld", year, static_cast<int>(month) + 1, day + 1);
}

std::string phone(long nation, RandomColumn& column) {
  const long area = column.number(100, 999);
  const long exchange = column.number(100, 999);
  return format("%ld-%ld-%ld-%ld", nation + 10, area, exchange, column.number(1000, 9999));
}

long partPrice(long part) { return 90000 + part / 10 % 20001 + part % 1000 * 100; }

constexpr long kToday = 1263;  // 1995-06-17, the benchmark's current date

}  // namespace

TpcData::TpcData() {
  makeCustomers();
  makeOrders();
  makeParts();
  makeRegions();
  makeSupplier();
}

const TpcData::Value* TpcData::value(std::uint64_t parentAndElement, std::size_t n) const {
  const auto found = values_.find(parentAndElement);
  return found != values_.end() && n < found->second.size() ? &found->second[n] : nullptr;
}

std::uint64_t TpcData::key(std::uint64_t parent, std::uint64_t element) { return hashOf({parent, element}); }

void TpcData::addText(std::string_view parent, std::string_view element, std::string text) {
  values_[key(hashText(parent), hashText(element))].push_back({.text = std::move(text)});
}

void TpcData::addChoice(std::string_view parent, std::string_view element, long choice) {
  values_[key(hashText(parent), hashText(element))].push_back({.text = {}, .choice = choice});
}

void TpcData::makeCustomers() {
  RandomColumn address(881155353), nation(1489529863), phones(1521138112), balance(298370230),
      segment(1140279430), comment(1335826707);
  for (long id = 1; id <= 15; ++id) {
    addText("C", "Key", std::to_string(id));
    addText("C", "Name", format("Customer#%09ld", id));
    addText("C", "Addr", address.text(10, 40));
    const long nationKey = nation.number(0, 24);
    addText("C", "Nation", std::to_string(nationKey));
    addText("C", "Phone", phone(nationKey, phones));
    addText("C", "Balance", money(balance.number(-99999, 999999)));
    addChoice("C", "MktSeg", segment.number(1, 5));
    addText("C", "Comment", comment.text(29, 116));
  }
}

void TpcData::makeOrders() {
  RandomColumn customer(851767375), orderDate(1066728069), priority(591449447), clerk(1171034773),
      orderComment(276090261), lineCount(1434868289), quantity(209208115), discount(554590007),
      tax(721958466), instruction(1371272478), mode(675466456), part(1808217256), shipDate(1769349045),
      commitDate(904914315), receiptDate(373135028), returnFlag(717419739), lineComment(1095462486);

  for (long id = 1; id <= 150; ++id) {
    long customerKey = 0;
    do customerKey = customer.number(1, 15);
    while (customerKey % 3 == 0);  // every third customer never orders
    const long ordered = orderDate.number(0, 2405);
    addText("O", "Key", std::to_string((id >> 3 << 5) + (id & 7)));  // keys are deliberately sparse
    addText("O", "CKey", std::to_string(customerKey));
    addText("O", "Date", date(ordered));
    addChoice("O", "Prio", priority.number(1, 5));
    addText("O", "Cl", format("Clerk#%09ld", clerk.number(1, 1000)));
    addText("O", "Pri2", "0");
    addText("O", "Comment", orderComment.text(19, 78));

    const long lines = lineCount.number(1, 7);
    lineCounts_.push_back(static_cast<int>(lines));
    long total = 0;
    long shippedLines = 0;
    for (long line = 1; line <= lines; ++line) {
      const long count = quantity.number(1, 50);
      const long percentOff = discount.number(0, 10);
      const long percentTax = tax.number(0, 8);
      const long partKey = part.number(1, 20);
      const long price = partPrice(partKey) * count;
      const long shipped = ordered + shipDate.number(1, 121);
      const long committed = ordered + commitDate.number(30, 90);
      const long received = shipped + receiptDate.number(1, 30);
      addText("Line", "PKey", std::to_string(partKey));
      addText("Line", "SKey", "1");
      addText("Line", "Count", std::to_string(line));
      addText("Line", "Qty", std::to_string(count));
      addText("Line", "Price", money(price));
      addText("Line", "Discount", money(percentOff));
      addText("Line", "Tax", money(percentTax));
      if (received <= kToday) {
        addChoice("Line", "RFlag", returnFlag.number(1, 100) > 50 ? 2 : 1);
      } else {
        addText("Line", "RFlag", "N");
      }
      addText("Line", "Status", shipped <= kToday ? "F" : "O");
      if (shipped <= kToday) ++shippedLines;
      addText("Line", "SDate", date(shipped));
      addText("Line", "CDate", date(committed));
      addText("Line", "RDate", date(received));
      addChoice("Line", "SI", instruction.number(1, 4));
      addChoice("Line", "SM", mode.number(1, 7));
      addText("Line", "Comment", lineComment.text(10, 43));
      total += price * (100 - percentOff) / 100 * (100 + percentTax) / 100;
    }
    addText("O", "Price", money(total));
    addText("O", "Status", shippedLines == lines ? "F" : shippedLines > 0 ? "P" : "O");
  }
}

void TpcData::makeParts() {
  RandomColumn maker(1), brand(46831694), type(1841581359), size(1193163244), container(727633698),
      partComment(804159733), quantity(1671059989), cost(1051288424), supplyComment(1961692154);
  for (long id = 1; id <= 20; ++id) {
    const long makerKey = maker.number(1, 5);
    addText("Part", "Key", std::to_string(id));
    addText("Part", "Mfgr", format("Manufacturer#%ld", makerKey));
    addText("Part", "Brand", format("Brand#%ld", makerKey * 10 + brand.number(1, 5)));
    addChoice("Part", "Type", type.number(1, 150));
    addText("Part", "Size", std::to_string(size.number(1, 50)));
    addChoice("Part", "Container", container.number(1, 40));
    addText("Part", "Price", money(partPrice(id)));
    addText("Part", "Comment", partComment.text(5, 22));
    for (int i = 0; i < 4; ++i) {
      addText("Supplier", "SuppKey", "1");
      addText("Supplier", "Qty", std::to_string(quantity.number(1, 9999)));
      addText("Supplier", "Cost", money(cost.number(100, 100000)));
      addText("Supplier", "Comment", supplyComment.text(49, 198));
    }
  }
}

void TpcData::makeRegions() {
  RandomColumn nationComment(606179079), regionComment(1500869201);
  for (int i = 0; i < 25; ++i) addText("Nation", "Comment", nationComment.text(28, 115));
  for (int i = 0; i < 5; ++i) addText("Region", "Comment", regionComment.text(28, 115));
}

void TpcData::makeSupplier() {
  RandomColumn address(706178559), nation(110356601), phones(884434366), balance(962338209),
      comment(1341315363);
  addText("Supplier", "SuppKey", "1");
  addText("Supplier", "SuppName", format("Supplier#%09ld", 1L));
  addText("Supplier", "Addr", address.text(10, 40));
  const long nationKey = nation.number(0, 24);
  addText("Supplier", "Nation", std::to_string(nationKey));
  addText("Supplier", "Phone", phone(nationKey, phones));
  addText("Supplier", "Balance", money(balance.number(-99999, 999999)));
  addText("Supplier", "Comment", comment.text(25, 100));
}

// Emit each order and line item in schema order. Most fields are known
// outright. For a categorical field, send the spelling on first use of
// each choice number. The choice numbers and their order are reproducible.
std::string rewriteOrders(std::string_view text, bool expand, std::size_t limit) {
  constexpr char marker = '\1';
  if (text.size() > limit || (!expand && text.find(marker) != text.npos)) return {};
  const auto start = expand ? text.find(marker) : text.find("<O>");
  if (start == text.npos) return {};
  TpcData data;
  std::string generated(text.substr(0, start));
  std::string compact(generated);
  compact += marker;
  auto tail = text.substr(start + 1);
  std::map<std::pair<std::string_view, long>, std::string_view> labels;
  const auto field = [&](std::string_view parent, std::size_t ordinal, std::string_view name) {
    const auto* value = data.value(TpcData::key(hashText(parent), hashText(name)), ordinal);
    if (!value) return false;
    generated.append(parent == "O" ? " <" : "  <").append(name).append(">");
    if (value->choice == 0) {
      generated += value->text;
    } else {
      auto& label = labels[{name, value->choice}];
      if (label.empty()) {
        if (!expand && generated.size() >= text.size()) return false;
        const auto source = expand ? tail : text.substr(generated.size());
        const auto length = source.substr(0, 129).find(expand ? '\n' : '<');
        if (length == 0 || length == source.npos) return false;
        label = source.substr(0, length);
        if (label.find_first_of("<\n") != label.npos) return false;
        if (expand)
          tail.remove_prefix(length + 1);
        else
          compact.append(label).append("\n");
      }
      generated += label;
    }
    generated.append("</").append(name).append(">\n");
    return generated.size() <= limit;
  };
  std::size_t item = 0;
  for (std::size_t order = 0; order < data.lineCounts().size(); ++order) {
    if (order) generated += '\n';
    generated += "<O>\n";
    for (auto tag : {"Key", "CKey", "Status", "Price", "Date", "Prio", "Cl", "Pri2", "Comment"})
      if (!field("O", order, tag)) return {};
    for (int i = 0; i < data.lineCounts()[order]; ++i, ++item) {
      generated += " <Line>\n";
      for (auto tag : {"PKey", "SKey", "Count", "Qty", "Price", "Discount", "Tax", "RFlag", "Status", "SDate",
                       "CDate", "RDate", "SI", "SM", "Comment"})
        if (!field("Line", item, tag)) return {};
      generated += " </Line>\n";
    }
    generated += "</O>";
  }
  if (expand) {
    if (generated.size() > limit || tail.size() > limit - generated.size()) return {};
    generated += tail;
    return generated;
  }
  // Require exact content, including attributes, nesting and whitespace.
  if (!text.starts_with(generated) || generated.size() <= compact.size()) return {};
  compact += text.substr(generated.size());
  return compact;
}

}  // namespace silpack::xml
