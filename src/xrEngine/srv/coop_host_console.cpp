// Anomaly Coop — the console of the dedicated host (docs/DEDICATED_HOST.md). On Windows a real console window: the exe is a
// GUI program, so the window comes from AllocConsole (the engine-b73 original, kept verbatim in coop_host_console.cpp.win32.orig).
//
// apple (M3-B, R5): a .app has no console window to allocate; the dedicated host runs in a terminal (or headless under a
// launcher). The same state machine on POSIX terms:
//   - the "window" is the terminal itself (stdin a tty): lines go to stdout in UTF-8, input is read from stdin and
//     converted UTF-8 → cp1251 (the game's text); no scroll-back pause, so a held reader is only the pipe case;
//   - a pipe or a file on stdin (a launcher, a test) is read beside the terminal, exactly as upstream;
//   - -coop_hidden: no terminal use at all, only that input; its end is quit; a redirected stdout gets the UTF-8
//     lines the terminal would show and the @rl lines;
//   - Ctrl+C (SIGINT), SIGTERM and SIGHUP ask the game to save and quit; there is no console-close event to wait in.
// The game's log comes through the logger's callback, filtered by xrCoop/srv/coop_dedicated_rules.h log_shown.
#include "stdafx.h"
#include "coop_host_console.h"

#include "../../xrCoop/srv/coop_dedicated_rules.h"
#include "../../xrCoop/srv/coop_line_writer.h"
#include "../../xrCoop/srv/coop_world_server_rules.h"

#include <atomic>
#include <cerrno>
#include <csignal>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <unistd.h>

namespace coop_console
{
namespace
{
constexpr size_t kMaxQueuedLines = 64;

std::atomic<bool> g_open{false};
std::atomic<bool> g_window{false}; // false with -coop_hidden: the process was started without a terminal of its own
std::atomic<bool> g_eof_quits{false}; // -coop_hidden: the end of the launcher's pipe is quit
std::atomic<int> g_level{coop::dedicated::kLogDefault};
std::atomic<bool> g_quit_asked{false};
std::atomic<bool> g_quit_done{false};
std::mutex g_lines_lock;
std::deque<std::string> g_lines;

// The window takes log lines only, never @rl lines.
using coop::world_server::LineWriter;
using coop::world_server::OutputQueue;

// The writers are made once and never destroyed: the logger calls log_line up to the process's exit, after this
// file's static objects are gone (the engine-b73 comment holds word for word).
LineWriter& window()
{
	static LineWriter* const w =
	    new LineWriter(OutputQueue(OutputQueue::kLogLines, OutputQueue::kRlLines, "console", "the terminal's output was paused"));
	return *w;
}

// -coop_hidden with a redirected standard output: the log and the @rl lines in UTF-8.
LineWriter& pipe()
{
	static LineWriter* const w = new LineWriter();
	return *w;
}

// The game's text is cp1251; a macOS terminal speaks UTF-8. The inverse of coop::world_server::cp1251_to_utf8 for the
// letters cp1251 actually carries (Cyrillic, Ё/ё, № and the punctuation an operator types into a console command).
unsigned char utf8_to_cp1251(const std::string& utf8, size_t& at)
{
	const unsigned char first = static_cast<unsigned char>(utf8[at]);
	if (first < 0x80)
	{
		++at;
		return first;
	}
	unsigned code = 0;
	int length = 0;
	if ((first & 0xE0) == 0xC0)
	{
		length = 2;
		code = first & 0x1F;
	}
	else if ((first & 0xF0) == 0xE0)
	{
		length = 3;
		code = first & 0x0F;
	}
	if (length == 0 || at + size_t(length) > utf8.size())
	{
		++at;
		return '?';
	}
	for (int i = 1; i < length; ++i)
	{
		const unsigned char next = static_cast<unsigned char>(utf8[at + size_t(i)]);
		if ((next & 0xC0) != 0x80)
		{
			++at;
			return '?';
		}
		code = (code << 6) | (next & 0x3F);
	}
	at += size_t(length);
	switch (code)
	{
	case 0x0401: return 0xA8; // Ё
	case 0x0451: return 0xB8; // ё
	case 0x2116: return 0xB9; // №
	case 0x0404: return 0xAA; // Є
	case 0x0454: return 0xBA; // є
	case 0x0406: return 0xB2; // І
	case 0x0456: return 0xB3; // і
	case 0x0407: return 0xAF; // Ї
	case 0x0457: return 0xBF; // ї
	case 0x0490: return 0xA5; // Ґ
	case 0x0491: return 0xB4; // ґ
	case 0x2013: return 0x96; // –
	case 0x2014: return 0x97; // —
	case 0x2018: return 0x91; // '
	case 0x2019: return 0x92; // '
	case 0x201C: return 0x93; // "
	case 0x201D: return 0x94; // "
	case 0x2026: return 0x85; // …
	case 0x00AB: return 0xAB; // «
	case 0x00BB: return 0xBB; // »
	case 0x00B7: return 0xB7; // ·
	default: break;
	}
	if (code >= 0x0410 && code <= 0x044F) // А..я
		return static_cast<unsigned char>(code - 0x0410 + 0xC0);
	if (code < 0x80)
		return static_cast<unsigned char>(code);
	return '?';
}

// The terminal's writer thread only: the line is already the game's cp1251 text, the terminal takes UTF-8.
bool write_window(const std::string& line)
{
	const std::string bytes = coop::world_server::output_line(line);
	ssize_t ignored = write(STDOUT_FILENO, bytes.data(), bytes.size());
	(void)ignored; // a failed write loses that line, the terminal stays
	return true;
}

// The pipe's writer thread only. A failed write: the parent closed its end, nobody will read the rest.
bool write_pipe(const std::string& line)
{
	const std::string bytes = coop::world_server::output_line(line);
	const ssize_t written = write(STDOUT_FILENO, bytes.data(), bytes.size());
	return written > 0 && size_t(written) == bytes.size();
}

// The writers' threads. A refused thread leaves that writer off and the server runs on without that output, as the
// engine's own thread_spawn runs on after a refused thread.
bool start_thread(void (*entry)(void*), void* arg)
{
	try
	{
		std::thread(entry, arg).detach();
	}
	catch (const std::system_error&)
	{
		return false;
	}
	return true;
}

// A line of the log or an answer: the window and the pipe, each in the order of the calls.
void push_log(const char* line)
{
	if (!line)
		return;
	if (g_window)
		window().push(line, false);
	pipe().push(line, false);
}

void push_line(std::string line)
{
	std::lock_guard<std::mutex> hold(g_lines_lock);
	if (g_lines.size() < kMaxQueuedLines)
		g_lines.push_back(std::move(line));
}

// A terminal: the bytes are UTF-8, converted to the game's cp1251, a line ends at a line feed (the terminal itself
// does the editing and the history, as the Windows console did for ReadConsoleW).
void read_terminal()
{
	std::string raw;
	char chunk[512];
	for (;;)
	{
		const ssize_t got = read(STDIN_FILENO, chunk, sizeof(chunk));
		if (got <= 0)
			return; // the terminal went away: the window's reader quits, the engine keeps running
		raw.append(chunk, size_t(got));
		size_t at = 0;
		while (at < raw.size())
		{
			if (raw[at] != '\n')
			{
				++at;
				continue;
			}
			std::string line;
			line.reserve(at);
			size_t i = 0;
			while (i < at)
			{
				if (raw[i] == '\r')
				{
					++i;
					continue;
				}
				line.push_back(char(utf8_to_cp1251(raw, i)));
			}
			push_line(std::move(line));
			raw.erase(0, at + 1);
			at = 0;
		}
	}
}

// A pipe or a file: the bytes are the game's own text, a line ends at a line feed.
void read_stream()
{
	std::string line;
	char chunk[512];
	for (;;)
	{
		const ssize_t got = read(STDIN_FILENO, chunk, sizeof(chunk));
		if (got <= 0)
		{
			if (!line.empty())
				push_line(line);
			if (g_eof_quits)
				g_quit_asked = true; // the launcher, or the host's game that owned it, is gone: save the world and go
			return;
		}
		for (ssize_t i = 0; i < got; ++i)
		{
			if (chunk[i] != '\n')
			{
				line.push_back(chunk[i]);
				continue;
			}
			push_line(line);
			line.clear();
		}
	}
}

extern "C" void coop_console_on_signal(int)
{
	// SIGINT (Ctrl+C), SIGTERM, SIGHUP: ask the game to save and quit. A std::atomic<bool> set from a handler is the
	// one thing this does beyond the upstream contract; there is no console-close event to spend kCloseWaitMs in.
	g_quit_asked = true;
}
} // namespace

void open()
{
	if (g_open)
		return;
	// what the process was started with, before the console takes the standard handles
	const bool stream = !isatty(STDIN_FILENO); // a pipe or a file at the start: a launcher, a test
	const bool out_stream = !isatty(STDOUT_FILENO);
	// -coop_hidden: no window of its own; the launcher owns the pipe, and its end means quit. A redirected output gets
	// the log and @rl. The command line is the engine's assembled parameter string (Core.Params), as GetCommandLineA
	// on Windows: the same -coop_hidden key check, no wide-character command line on this platform.
	const coop::dedicated::ConsolePlan plan =
	    coop::dedicated::console_plan(coop::dedicated::has_hidden_key(Core.Params), stream, out_stream);
	if (plan.write_output)
	{
		pipe().start(write_pipe, start_thread);
		rl_line(coop::world_server::format(coop::world_server::Record::of_phase(coop::world_server::Phase::Starting)).c_str());
	}
	g_window = plan.window;
	g_eof_quits = plan.eof_quits;
	if (plan.window)
		window().start(write_window, start_thread);
	// Ctrl+C and friends: the game saves and quits (the Windows handler waits kCloseWaitMs on CTRL_CLOSE_EVENT; a
	// signal handler must not wait, and there is no console-close event on this platform).
	signal(SIGINT, coop_console_on_signal);
	signal(SIGTERM, coop_console_on_signal);
	signal(SIGHUP, coop_console_on_signal);
	g_open = true;
	// The reader of the terminal (as the Windows console reads CONIN$) or of the pipe beside it, on a thread of its
	// own, as upstream: the terminal exists whenever the window does, the pipe only when the plan says so.
	if (plan.window)
		start_thread(reinterpret_cast<void (*)(void*)>(read_terminal), nullptr);
	else if (plan.read_input)
		start_thread(reinterpret_cast<void (*)(void*)>(read_stream), nullptr);
}

void log_line(const char* line)
{
	if (!g_open || !coop::dedicated::log_shown(line, g_level))
		return;
	push_log(line);
}

void rl_line(const char* line)
{
	if (line)
		pipe().push(line, true);
}

// public API: The dedicated server reads the state of the engine output pipe.
bool output_on() { return pipe().on(); }

// public API: The dedicated server flushes the engine output pipe before exit.
bool flush_output(unsigned ms) { return pipe().flush(ms); }

// public API: The dedicated server flushes the operator window before exit.
bool flush_window(unsigned ms) { return window().flush(ms); }

void stop_output()
{
	window().close();
	pipe().close();
}

void set_log_level(int level) { g_level = level; }
int log_level() { return g_level; }

void print(const char* line)
{
	if (g_open)
		push_log(line);
}

void set_title(const char* title)
{
	// A macOS terminal window's title is the shell's business: no SetConsoleTitleW equivalent is touched from here.
	(void)title;
}

bool next_line(char* out, size_t size)
{
	std::lock_guard<std::mutex> hold(g_lines_lock);
	if (g_lines.empty() || !size)
		return false;
	std::strncpy(out, g_lines.front().c_str(), size - 1);
	out[size - 1] = '\0';
	g_lines.pop_front();
	return true;
}

bool quit_asked() { return g_quit_asked; }
void quit_done() { g_quit_done = true; }
} // namespace coop_console
