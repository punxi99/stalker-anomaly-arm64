// apple (M3-B, R6): adapted from engine-b73 src/xrCore/DateTime.cpp.
// RayLink's xr_string class (xrstring.h, with the static ToString()) is not ported here:
// apple's xr_string is a typedef of std::basic_string with the engine's xalloc allocator
// (src/xrCore/_stl_extensions.h), so the numbers go through std::to_string and an explicit
// xr_string. Everything else is as upstream.
#include "stdafx.h"
#include "DateTime.hpp"

#include <string>

namespace
{
xr_string number_to_string(const int value)
{
	return xr_string(std::to_string(value).c_str());
}

// The two-digit rendering upstream spelled as "0" + ToString(v) for the single digits.
xr_string two_digits(const int value)
{
	const std::string text = (value < 10) ? std::string("0") + std::to_string(value) : std::to_string(value);
	return xr_string(text.c_str());
}
} // namespace

Time::Time()
{
	t = time(nullptr);
	aTm = *localtime(&t);
}

int Time::GetSeconds() const
{
	return aTm.tm_sec;
}

int Time::GetMinutes() const
{
	return aTm.tm_min;
}

int Time::GetHours() const
{
	return aTm.tm_hour;
}

int Time::GetDay() const
{
	return aTm.tm_mday;
}

int Time::GetMonth() const
{
	return aTm.tm_mon + 1;
}

int Time::GetYear() const
{
	return aTm.tm_year + 1900;
}

Time::string Time::GetSecondsString() const
{
	return two_digits(GetSeconds());
}

Time::string Time::GetMinutesString() const
{
	return two_digits(GetMinutes());
}

Time::string Time::GetHoursString() const
{
	return two_digits(GetHours());
}

Time::string Time::GetDayString() const
{
	return two_digits(GetDay());
}

Time::string Time::GetMonthString() const
{
	return two_digits(GetMonth());
}

Time::string Time::GetYearString() const
{
	return number_to_string(GetYear());
}
