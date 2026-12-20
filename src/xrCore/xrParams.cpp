// apple (M3-B, R6): adapted from engine-b73 src/xrCore/xrParams.cpp.
// Two changes: magic_enum comes from "3rd party/magic_enum/magic_enum.hpp" (vendored v0.9.7 core header, MIT),
// and RayLink's xr_string class API (Split/StartWith) is spelled with std::string, matching apple's
// xr_string typedef (src/xrCore/_stl_extensions.h). The parameter names and semantics are unchanged.
#include "stdafx.h"
#include "xrParams.h"

#include <magic_enum/magic_enum.hpp>

namespace
{
xr_vector<xr_string> split_command_line(const xr_string& line, char separator)
{
	xr_vector<xr_string> parts;
	size_t begin = 0;
	while (begin <= line.size())
	{
		const size_t end = line.find(separator, begin);
		if (end == xr_string::npos)
		{
			parts.push_back(line.substr(begin));
			break;
		}
		parts.push_back(line.substr(begin, end - begin));
		begin = end + 1;
	}
	return parts;
}
} // namespace

void xrParams::LoadParams()
{
	xr_string CommandLine = Core.Params;
	auto CommandList = split_command_line(CommandLine, ' ');

	for (auto& Command : CommandList)
	{
		if (Command.compare(0, 1, "-") != 0)
			continue;

		Command = Command.substr(1);

		// Special handle for some commands
		if (Command == "60hz") Command = "_" + Command;
		else if (Command == "-dxgi-old") Command = "dxgi_old";
		else if (Command == "-dxgi-dbg") Command = "dxgi_dbg";

		auto EnumData = magic_enum::enum_cast<ECoreParams>(Command);
		if (EnumData.has_value())
		{
			Core.ParamsData.set(EnumData.value(), true);
		}
	}
}
