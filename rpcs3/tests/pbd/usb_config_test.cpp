#include "pbd_test.h"
#include "stdafx.h"
#include "Emu/system_config.h"

using pbd::test::check;

PBD_TEST(PbdUsbConfiguration, AnOlderProfileKeepsHostDevicesOff)
{
	cfg::node settings;
	cfg_root::node_io io(&settings);
	check(!io.usb_passthrough);
	check(settings.from_string("Input/Output:\n  Keep pads connected: true\n"));
	check(io.keep_pads_connected);
	check(!io.usb_passthrough);
}

PBD_TEST(PbdUsbConfiguration, ARunningGameKeepsItsChoiceOfHostDevices)
{
	cfg::node settings;
	cfg_root::node_io io(&settings);
	constexpr auto enabled = "Input/Output:\n  Keep pads connected: true\n  Host USB passthrough: true\n";
	constexpr auto disabled = "Input/Output:\n  Keep pads connected: false\n  Host USB passthrough: false\n";

	check(settings.from_string(enabled, true));
	check(io.keep_pads_connected && !io.usb_passthrough);
	check(settings.from_string(enabled));
	check(io.usb_passthrough);
	check(settings.from_string(disabled, true));
	check(!io.keep_pads_connected && io.usb_passthrough);
	check(settings.from_string(disabled));
	check(!io.usb_passthrough);
}

PBD_TEST(PbdUsbConfiguration, RestoringDefaultsStopsHostAccessOnTheNextBoot)
{
	cfg::node settings;
	cfg_root::node_io io(&settings);
	check(settings.from_string("Input/Output:\n  Host USB passthrough: true\n"));
	check(io.usb_passthrough);
	settings.from_default();
	check(!io.usb_passthrough);
}
