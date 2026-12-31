#include "pbd_test.h"

#include "Input/ds3_pad_handler.h"
#include "Input/ds4_pad_handler.h"
#include "Input/dualsense_pad_handler.h"

namespace
{
	using pbd::test::check;

	// One DS4 slot bound to one port. Nothing here opens a real device.
	class one_slot final : public hid_pad_handler<DS4Device>
	{
	public:
		explicit one_slot(pad_handler type = pad_handler::ds4)
			: hid_pad_handler(type, {})
		{
			auto device = std::make_shared<DS4Device>();
			device->config = &config;
			device->player_id = 1;
			device->path = "first path";
			device->report_usb.common.buttons[0] = 0x28; // Cross
			m_controllers.emplace("DS4 Pad #1", device);
			m_enumerated_devices = m_new_enumerated_devices = {device->path};
			m_bindings.emplace_back(std::make_shared<Pad>(pad_handler::ds4, 1, 0, 0, 0), device, nullptr);
		}

		void unplug()
		{
			m_new_enumerated_devices.clear();
			m_scan_ready = true;
			update_devices();
		}

		std::shared_ptr<DS4Device> slot()
		{
			return m_controllers.at("DS4 Pad #1");
		}

		std::shared_ptr<PadDevice> played()
		{
			return m_bindings.front().device;
		}

		void init_config(cfg_pad*) override
		{
		}

		void reconnect(bool fresh)
		{
			if (fresh)
			{
				m_new_enumerated_devices = {"second path"};
				m_scan_ready = true;
			}
			update_devices();
		}

		bool without_slots()
		{
			m_controllers.clear();
			reconnect(true);
			return m_retry_add;
		}

		unsigned attempts = 0;
		cfg_pad config;

	private:
		void check_add_device(hid_device*, hid_enumerated_device_view path, std::wstring_view) override
		{
			if (++attempts == 2)
				slot()->path = path;
		}

		int send_output_report(DS4Device*) override
		{
			return 0;
		}

		DataStatus get_data(DS4Device*) override
		{
			return DataStatus::NoNewData;
		}
	};
} // namespace

PBD_TEST(PbdControllerReconnect, APortInPlayFollowsItsPadToANewPath)
{
	one_slot pads;
	const auto before = pads.played();
	pads.unplug();
	check(pads.slot() != before && pads.played() == pads.slot(), "the port reads the slot the returning pad is given");
	check(pads.played()->config == &pads.config && pads.played()->player_id == 1);
	check(pads.slot()->report_usb.common.buttons[0] == 0x08, "a press held while unplugging is not carried over");
}

PBD_TEST(PbdControllerReconnect, ASonyPadIsReleasedBeforeItsFirstReport)
{
	const auto centred = [](const auto& report)
	{
		return report.x == 0x80 && report.y == 0x80 && report.rx == 0x80 && report.ry == 0x80;
	};
	const DS4Device ds4;
	for (const auto* report : {&ds4.report_usb.common, &ds4.report_bt.common})
		check(centred(*report) && report->buttons[0] == 0x08 && !report->buttons[1] && !report->z && !report->rz);
	DualSenseDevice dualsense;
	for (const bool simple : {true, false})
	{
		dualsense.data_mode = simple ? DualSenseDevice::DualSenseDataMode::Simple : DualSenseDevice::DualSenseDataMode::Enhanced;
		dualsense.reset_report();
		const auto& report = dualsense.report;
		for (const auto& point : report.points)
			check(point.contact & reports::DUALSENSE_TOUCH_POINT_INACTIVE, "no touch in the top left corner");
		check(centred(report) && !report.rz && !report.buttons[1]);
		check((simple ? report.z : report.buttons[0]) == 8, "released d-pad");
		check((simple ? report.buttons[0] : report.z) == 0, "released L2 even with a zero threshold");
	}
	const ds3_device ds3;
	check(ds3.report.lsx == 0x80 && ds3.report.lsy == 0x80 && ds3.report.rsx == 0x80 && ds3.report.rsy == 0x80 && !ds3.report.buttons[0]);
}

#ifdef _WIN32
PBD_TEST(PbdControllerReconnect, RetryAnUnclaimedPathOnlyOnTheNextScan)
{
	// The Windows Move path lets the handler open the device, so the stub controls both attempts.
	one_slot pads(pad_handler::move);
	pads.unplug();
	pads.reconnect(true);
	pads.reconnect(false);
	check(pads.attempts == 1 && pads.slot()->path.empty());
	pads.reconnect(true);
	pads.reconnect(true);
	check(pads.attempts == 2 && pads.slot()->path == "second path" && pads.played() == pads.slot());
	pads.unplug();
	check(!pads.without_slots(), "no repeated scans just because all slots are taken");
}
#endif
