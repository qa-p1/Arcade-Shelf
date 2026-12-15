#include "core/Rank.h"

namespace Shelf::Rank {
QStringList keys(const Frecency &frecency) { return frecency.toJson().value(QStringLiteral("entries")).toObject().keys(); }
} // namespace Shelf::Rank
