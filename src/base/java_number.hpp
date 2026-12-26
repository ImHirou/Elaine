// SPDX-License-Identifier: GPL-3.0-or-later
// Numbers as Java prints them. Vanilla puts numbers into text a client is sent - a coordinate in
// a command's answer, a float in an NBT tag that is shown - by String.valueOf and String.format,
// and a client that shows our text beside vanilla's must see the same digits.
#pragma once

#include <string>

#include "base/types.hpp"

namespace base {

// Double.toString / Float.toString (the JDK since 19): the shortest digits that read back as
// the same value - two of them at least, the nearest such pair where one would do - as
// "123.45" from a thousandth up to ten million and as "1.2345E-5" outside; "NaN", "Infinity",
// "-0.0".
std::string java_double(double v);
std::string java_float(float v);

// String.format(Locale.ROOT, "%.<decimals>f", v): rounded half up from the shortest decimal
// form of the double - java.util.Formatter does not round the binary value, as printf does
// ("%.2f" of 1.005 is "1.01").
std::string java_format_fixed(double v, u32 decimals);

// new DecimalFormat("#"), with fifteen digits behind the point at the most (MacroFunction.stringify): "1", "1.5" - and ".5", for
// the pattern asks for no digit before the point; "-0" of what is less than nought and rounds to it. No exponent. Rounded half to
// even, by what the double is and not by the digits it is written with. (Held against the JDK's over 200 000 numbers: two
// differed in their seventeenth digit, of 10^25, where the digits that class goes by are not the nearest.)
std::string java_decimal(double v);

}  // namespace base
