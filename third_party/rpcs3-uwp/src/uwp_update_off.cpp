// Chris Game Library build of rpcs3-xbox: no update check. The core is part
// of Chris Game Library and updates with it, so it never asks GitHub for
// rpcs3-xbox releases. Replaces uwp/app/uwp_update.cpp (same interface).
#include "stdafx.h"
#include "uwp_update.h"

#include <cstdlib>
#include <sstream>

namespace uwp_update
{
	const std::string& app_version()
	{
		static const std::string v = "Chris Game Library";
		return v;
	}
	void start(std::function<void()>) {}
	status get_status() { return status::unknown; }
	std::string latest_version() { return {}; }

	int compare(const std::string& a, const std::string& b)
	{
		std::istringstream sa(a), sb(b);
		std::string pa, pb;
		while (true)
		{
			const bool ga = static_cast<bool>(std::getline(sa, pa, '.'));
			const bool gb = static_cast<bool>(std::getline(sb, pb, '.'));
			if (!ga && !gb)
				return 0;
			const long va = ga ? std::strtol(pa.c_str(), nullptr, 10) : 0;
			const long vb = gb ? std::strtol(pb.c_str(), nullptr, 10) : 0;
			if (va != vb)
				return va < vb ? -1 : 1;
		}
	}
}
