// SPDX-License-Identifier: GPL-3.0-or-later
// `enchantment_provider/`: EnchantmentProvider.DIRECT_CODEC, its three types (EnchantmentProviderTypes).
#include <algorithm>
#include <iterator>
#include <memory>
#include <string>

#include "proto/registries.hpp"
#include "server/packs/enchantment_provider.hpp"
#include "server/packs/once.hpp"
#include "server/packs/read/readers.hpp"
#include "server/packs/record.hpp"

namespace server::packs {

namespace {
constexpr std::string_view kFolder = "enchantment_provider";

bool read_provider(const Reading& r, const Element& e, std::string& why, EnchantmentProvider& out) {
    static constexpr std::string_view kKinds[] = {"minecraft:single", "minecraft:by_cost", "minecraft:by_cost_with_difficulty"};
    constexpr i32 kMostPart = 10000;  // EnchantmentsByCostWithDifficulty.MAX_ALLOWED_VALUE_PART
    Record in(r, e, why);
    const std::string type = in.id("type");
    const auto* const kind = std::ranges::find(kKinds, type);
    if (in.good() && kind == std::end(kKinds)) in.no("Unknown registry key in minecraft:enchantment_provider_type: " + type);
    if (!in.good()) return false;
    out.kind = static_cast<EnchantmentProvider::Kind>(kind - kKinds);
    if (out.kind == EnchantmentProvider::kSingle) {
        out.enchantment = static_cast<u16>(in.entry("enchantment", "enchantment"));
        read_int_provider(r, in, "level", why, out.number);
    } else {
        out.enchantments = read_set(r, in, "enchantments", "enchantment", proto::Tags::Use::kWalked);
        if (out.kind == EnchantmentProvider::kByCost)
            read_int_provider(r, in, "cost", why, out.number);
        else
            out.min_cost = in.whole("min_cost", 1, kMostPart), out.span = in.whole("max_cost_span", 0, kMostPart);
    }
    return in.good();
}
}  // namespace

std::shared_ptr<const EnchantmentProviders> read_enchantment_providers(const Reading& r, bool jars) {
    auto made = std::make_shared<EnchantmentProviders>();
    made->all.resize(proto::reg::enchantment_provider::count());
    usize next = 0;
    r.each(kFolder, [&](const Element& e, std::string& why) {
        auto its = std::make_shared<EnchantmentProvider>();
        if (!r.files.may().keep(sizeof *its) || !read_provider(r, e, why, *its)) return false;
        made->all.at(jars ? next++ : r.numbers.find(kFolder, e.id)) = std::move(its);
        return true;
    });
    return made;
}
void read_enchantment_providers(const Reading& r, Once& out) {
    if (r.wants(kFolder)) out.start.providers = read_enchantment_providers(r, false);
}

}  // namespace server::packs
