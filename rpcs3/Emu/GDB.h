// Modified by Project Backdash, 2026-12-10.
#pragma once

#include "Utilities/Thread.h"
#include <string>
#include <atomic>
#include <mutex>
#include <set>

struct gdb_cmd;

class cpu_thread;
class ppu_thread;

class gdb_thread
{
	static const u64 ALL_THREADS = 0xffffffffffffffff;
	static const u64 ANY_THREAD = 0;

	int server_socket = -1;
	int client_socket = -1;
	shared_ptr<cpu_thread> selected_thread{};
	u64 continue_ops_thread_id = ANY_THREAD;
	u64 general_ops_thread_id = ANY_THREAD;
	bool resume_on_disconnect = false;
	bool session_active = false;
	const char* session_error = nullptr;
	std::mutex session_mutex;
	std::set<u32> session_paused_threads;
	std::set<u32> session_breakpoints;
	u64 stepping_thread_id = ANY_THREAD;
	void cleanup_session();
	bool fail_session(const char* message);

	//initialize server socket and start listening
	void start_server();
	//read at most cnt bytes to buf, returns number of bytes actually read
	int read(void* buf, int cnt);
	//reads one character
	bool read_char(char& result);
	//reads pairs of hex characters and returns their integer value
	bool read_hexbyte(u8& result);

	// False means checksum mismatch or a failure recorded in session_error.
	bool try_read_cmd(gdb_cmd& out_cmd);

	// Retry checksum mismatches; return false on transport/protocol failure.
	bool read_cmd(gdb_cmd& out_cmd);
	//send cnt bytes from buf to client
	bool send(const char* buf, int cnt);
	//send character to client
	bool send_char(char c);
	//acknowledge packet, either as accepted or declined
	bool ack(bool accepted);
	//sends command body cmd to client
	bool send_cmd(std::string_view cmd);
	//sends command to client until receives positive acknowledgement
	//returns false in case some error happened, and command wasn't sent
	bool send_cmd_ack(std::string_view cmd);
	//appends encoded char c to string str, and returns checksum. encoded byte can occupy 2 bytes
	static u8 append_encoded_char(char c, std::string& str);
	//convert u8 to 2 byte hexademical representation
	static std::string to_hexbyte(u8 i);
	//choose thread, support ALL_THREADS and ANY_THREAD values, returns true if some thread was selected
	bool select_thread(u64 id);
	//returns register value as hex string by register id (in gdb), in case of wrong id returns empty string
	static std::string get_reg(ppu_thread* thread, u32 rid);
	//sets register value to hex string by register id (in gdb), in case of wrong id returns false
	static bool set_reg(ppu_thread* thread, u32 rid, std::string_view value);
	//returns size of register with id rid in bytes, zero if invalid rid is provided
	static u32 get_reg_size(ppu_thread* thread, u32 rid);
	//send reason of stop, returns false if sending response failed
	bool send_reason();

	bool wait_with_interrupts();

	//commands
	bool cmd_extended_mode(const gdb_cmd& cmd);
	bool cmd_reason(const gdb_cmd& cmd);
	bool cmd_supported(const gdb_cmd& cmd);
	bool cmd_thread_info(const gdb_cmd& cmd);
	bool cmd_current_thread(const gdb_cmd& cmd);
	bool cmd_read_register(const gdb_cmd& cmd);
	bool cmd_write_register(const gdb_cmd& cmd);
	bool cmd_read_memory(const gdb_cmd& cmd);
	bool cmd_write_memory(const gdb_cmd& cmd);
	bool cmd_read_all_registers(const gdb_cmd& cmd);
	bool cmd_write_all_registers(const gdb_cmd& cmd);
	bool cmd_set_thread_ops(const gdb_cmd& cmd);
	bool cmd_attached_to_what(const gdb_cmd& cmd);
	static bool cmd_kill(const gdb_cmd& cmd);
	bool cmd_continue_support(const gdb_cmd& cmd);
	bool cmd_vcont(const gdb_cmd& cmd);
	bool cmd_set_breakpoint(const gdb_cmd& cmd);
	bool cmd_remove_breakpoint(const gdb_cmd& cmd);
	bool cmd_detach(const gdb_cmd& cmd);

public:
	bool from_breakpoint = true;
	std::atomic<bool> paused{false};
	std::atomic<u64> pausedBy{0};

	gdb_thread() noexcept;
	~gdb_thread();
	gdb_thread(const gdb_thread&) = delete;
	gdb_thread& operator=(const gdb_thread&) = delete;

	void operator()();
	void pause_from(cpu_thread* t);

	static constexpr auto thread_name = "GDB Server"sv;
};

using gdb_server = named_thread<gdb_thread>;
