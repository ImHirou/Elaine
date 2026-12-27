// SPDX-License-Identifier: GPL-3.0-or-later
#include "server/packs/of_the_start.hpp"

#include <algorithm>
#include <utility>
#include <vector>

#include "proto/tags.hpp"
#include "server/items/trade_stock.hpp"
#include "server/packs/block_transformer.hpp"
#include "server/packs/enchantment_effects.hpp"
#include "server/packs/enchantment_provider.hpp"
#include "server/packs/library.hpp"
#include "server/packs/read/readers.hpp"

namespace server::packs {

namespace {
OfTheStart& kept() {
    static OfTheStart& start = *new OfTheStart;
    return start;
}

// The jar's files of these kinds, and nothing else, for as long as they are read.
struct Jars {
    Jars() : files(vanilla(), &named) {}

    static std::vector<Pack> vanilla() {
        std::vector<Pack> only(1);
        only[0].id = kVanilla, only[0].source = Pack::kBuiltIn;
        return only;
    }
    static bool named(std::string_view folder) {
        return folder == "villager_trade" || folder == "trade_set" || folder == "enchantment_provider" ||
               folder == "block_transformer";
    }
    template <class T>
    std::shared_ptr<const T> read(std::shared_ptr<const T> (*reader)(const Reading&, bool)) {
        const proto::ThreadTags of_the_jar(nullptr);
        Problems problems(files);
        Reading r{files, numbers, problems, no_lines};
        r.whole = true;
        std::shared_ptr<const T> its = reader(r, true);
        // (Something of the jar's that a filter has taken, by its name: the rows know what to do.)
        return problems.none() ? its : nullptr;
    }

    const Resources files;
    const Numbers numbers;
    const Compilation no_lines;
};

template <class T>
std::shared_ptr<const T> followed(const proto::Tags* tags, const std::shared_ptr<const T>& last,
                                  const std::shared_ptr<const T>& start, std::shared_ptr<const T> (*reader)(const Reading&, bool),
                                  Allowance* may) {
    if (!start && !tags) return nullptr;  // the program's rows, made of the jar's tags
    if (const std::shared_ptr<const T>& its = last ? last : start; its)
        return with_tags(its, tags ? *tags : proto::Tags::of_the_jar(), may);
    const std::shared_ptr<const T> jars = Jars().read(reader);
    if (!jars) return nullptr;
    std::shared_ptr<const T> now = with_tags(jars, *tags, may);
    return now == jars ? nullptr : now;
}

}  // namespace

const OfTheStart& of_the_start() { return kept(); }
void set_of_the_start(OfTheStart its) { kept() = std::move(its); }

void follow_tags(const proto::Tags* tags, const Library* last, Library& out, Allowance* may) {
    const OfTheStart& start = of_the_start();
    using std::shared_ptr;
    out.trades = followed(tags, last ? last->trades : shared_ptr<const trades::Stock>(), start.trades, &read_stock, may);
    out.providers = followed(tags, last ? last->providers : shared_ptr<const EnchantmentProviders>(), start.providers,
                             &read_enchantment_providers, may);
    out.transformers = followed(tags, last ? last->transformers : shared_ptr<const BlockTransformers>(), start.transformers,
                                &read_transformers, may);
    if (const shared_ptr<const EnchantmentEffects>& its = last && last->effects ? last->effects : start.effects; its)
        out.effects = with_tags(its, tags ? *tags : proto::Tags::of_the_jar(), may);
}

}  // namespace server::packs
