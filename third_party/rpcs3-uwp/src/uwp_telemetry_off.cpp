// Chris Game Library build of rpcs3-xbox: telemetry removed.
//
// rpcs3-xbox (GPL-2.0, github.com/emelin2004/rpcs3-xbox) can send opt-in
// telemetry to its developer's server; its author asks forks to remove it.
// This file replaces uwp/app/uwp_telemetry.cpp: same interface, nothing is
// collected, queued or sent, and consent is never asked. Only tls_roots()
// keeps real content - game-patch downloads (uwp_patches.cpp) check HTTPS
// servers against it.
#include "stdafx.h"
#include "uwp_telemetry.h"
#include "Utilities/Config.h"

namespace uwp_telemetry
{
	namespace
	{
#include "uwp_telemetry_roots.inc"

		struct telemetry_cfg : cfg::node
		{
			cfg::_bool enabled{this, "Send logs to the developer", false};
		};
		telemetry_cfg g_cfg_tel;
		const std::string g_no_id;
	}

	void init(const std::string&) {}
	const std::string& install_id() { return g_no_id; }
	consent get_consent() { return consent::no; }
	void set_consent(bool) {}
	cfg::_bool& setting() { return g_cfg_tel.enabled; }
	void on_game_started() {}
	void on_game_stopped() {}
	void on_suspend() {}
	void on_resume() {}
	void on_fatal(std::string_view) {}
	std::string_view tls_roots() { return {s_telemetry_roots, sizeof(s_telemetry_roots) - 1}; }
	std::string consent_title() { return {}; }
	std::string consent_text() { return {}; }
}
