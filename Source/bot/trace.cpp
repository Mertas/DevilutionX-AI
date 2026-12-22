/**
 * @file bot/trace.cpp
 *
 * Implementation of the bot trace file.
 */
#include "bot/trace.h"

#include <cstring>

#include "bot/log.h"
#include "bot/settings.h"
#include "bot/state.h"
#include "levels/gendung.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>

namespace devilution::bot {

bool IsEnabled()
{
	static const bool enabled = std::getenv("DEVX_BOT") != nullptr;
	if (runtimeBotStopped)
		return false;               // the panel's Stop button holds, whatever started the bot
	return enabled || runtimeBotActive;
}

void StartRuntimeBot()
{
	runtimeBotStopped = false;
	// The panel's Start is an explicit "play, bot": a stale Auto-play=off in the ini
	// must not silently veto it (Tick would trace "started" and never issue an order).
	ApplyBotAutoOnStart();
	if (runtimeBotActive)
		return;
	runtimeBotActive = true;
	runtimeNormalMode = true;
	// The field kept saying "stopped" after Start: the status text has to follow the state, not the
	// last order.
	SetStatusText("bot: started");
	Trace("bot: started from the in-game panel");
	NoteMoment("The bot takes the hero in hand", UiFlags::ColorUiGold);
}

namespace {

/**
 * @brief The trace file, opened once for the whole run.
 *
 * Opening and closing it per line (the old Trace/TraceFmt) made a traced run pay a
 * path lookup and a close flush for every order line -- thousands per minute. The
 * handle stays open and each line is flushed, so a crash still keeps everything
 * written up to the last line, exactly like the per-line open did.
 */
FILE *TraceFile()
{
	static FILE *file = []() -> FILE * {
		const char *path = std::getenv("DEVX_BOT_TRACE");
		if (path == nullptr)
			return nullptr;
		FILE *opened = std::fopen(path, "a");
		if (opened == nullptr)
			std::fprintf(stderr, "bot: cannot open trace file %s\n", path);
		return opened;
	}();
	return file;
}

void WriteTraceLine(const char *line)
{
	if (FILE *file = TraceFile(); file != nullptr) {
		std::fprintf(file, "%s\n", line);
		std::fflush(file);
	}
}

} // namespace

void Trace(const char *message)
{
	RecordEvent(message);
	WriteTraceLine(message);
}

void TraceFmt(const char *format, ...)
{
	char line[1024];
	va_list args;
	va_start(args, format);
	std::vsnprintf(line, sizeof(line), format, args);
	va_end(args);
	// The panel log gets every formatted line, file or no file. The early return that used to
	// stand here meant that without DEVX_BOT_TRACE the panel saw only the plain Trace() calls:
	// forty lines of "saved" and "dmg=" for a whole run, and not one of the perception, work,
	// order or arrow-verdict lines that explain it. Diagnosing from such a copy was guesswork.
	RecordEvent(line);
	WriteTraceLine(line);
}

/**
 * @brief Stamp the order the bot just gave, and trace a change of it.
 *
 * A slice of the trace then shows which goal the hero was walking for, which is what a
 * ping-pong hides. A change of *kind* is always worth a line; the same kind moving from tile
 * to tile (a chase, an attack) is logged at most twice a second, because one "act chase" line
 * per step buried everything else.
 */
int lastOrderIssuedTick = -100000;
int lastOrderIssuedHeartbeat = -100000;

void NoteOrder(const char *kind, Point at)
{
	static char lastKind[32] = "";
	static Point lastAt { -1, -1 };
	static int lastActLogTick = -1000;
	if (std::strcmp(lastKind, kind) != 0 || lastAt != at) {
		if (std::strcmp(lastKind, kind) != 0 || ticks - lastActLogTick > 120) {
			TraceFmt("bot: act %s at (%d,%d) why=%s", kind, at.x, at.y, lastOrderWhy);
			lastActLogTick = ticks;
		}
		std::snprintf(lastKind, sizeof(lastKind), "%s", kind);
		lastAt = at;
	}
	orderKind = kind;
	orderAt = at;
	lastOrderIssuedTick = ticks;
	lastOrderIssuedHeartbeat = heartbeat;
}


namespace {

struct StatusPhrase {
	const char *verb;       // with a detail: "<verb> <detail>"
	const char *fallback;   // without one
};

/** @brief How an order reads in the panel: what the hero is doing, never a bare "thinking". */
StatusPhrase PhraseFor(std::string_view kind)
{
	if (kind == "attack")
		return { "Attacking", "a monster" };
	if (kind == "chase" || kind == "chase-same" || kind == "chase-raw")
		return { "Chasing", "a monster" };
	if (kind == "pickup")
		return { "Picking up", "loot" };
	if (kind == "object")
		return { "Opening", "a container" };
	if (kind == "door")
		return { "Opening", "a door" };
	if (kind == "stairs")
		return wantTown ? StatusPhrase { "Walking to", "town" } : StatusPhrase { "Walking to", "the stairs down" };
	if (kind == "quest")
		return { "Walking to", "the quest objective" };
	if (kind == "talk")
		return { "Talking to", "one of the townsfolk" };
	if (kind == "portal")
		return { "Walking to", "the town portal" };
	if (kind == "sector")
		return { "Searching", "an unexplored corner of this floor" };
	if (kind == "wander")
		return { "Wandering to", "the next unexplored corner" };
	if (kind == "shoot" || kind == "shoot-step")
		return { "Aiming at", "a monster" };
	if (kind == "kite")
		return { "Falling back to", "open ground" };
	if (kind == "hold-range")
		return { "Keeping its distance from", "the monster" };
	if (kind == "potion")
		return { "Drinking", "a healing potion" };
	if (kind == "mana-flask")
		return { "Drinking", "a mana potion" };
	if (kind == "elixir")
		return { "Drinking", "an elixir" };
	if (kind == "mana-shield")
		return { "Recasting", "the mana shield" };
	if (kind == "heal-scroll")
		return { "Reading", "a healing scroll" };
	if (kind == "read")
		return { "Reading", "the book" };
	if (kind == "flee")
		return { "Retreating from", "a monster" };
	if (kind == "order")
		return { "Following", "orders" };
	if (kind == "unstick")
		return { "Working free", "from a corner" };
	if (kind == "barrel")
		return { "Smashing open", "a barrel" };
	if (kind == "break-free attack")
		return { "Fighting free of", "the monster blocking the way" };
	// Every kind the bot issues has a phrase above; this line only keeps a future one readable.
	return { "Working on", "the current order" };
}

/** @brief The chronicle store: the last few noteworthy moments of the run. */
std::deque<std::pair<std::string, UiFlags>> *ChronicleStore()
{
	static std::deque<std::pair<std::string, UiFlags>> lines;
	return &lines;
}

char statusLive[160] = "";
char statusHold[160] = "";
int statusHoldUntil = 0;
char orderDetail[64] = "";

} // namespace

std::string_view CurrentStatusText()
{
	if (statusHold[0] != '\0' && ticks < statusHoldUntil)
		return statusHold;
	return statusLive;
}

void SetOrderDetail(std::string_view detail)
{
	std::snprintf(orderDetail, sizeof(orderDetail), "%.*s", static_cast<int>(detail.size()), detail.data());
}

void SetStatusHold(std::string_view text, int holdTicks)
{
	std::snprintf(statusHold, sizeof(statusHold), "%.*s", static_cast<int>(text.size()), text.data());
	statusHoldUntil = ticks + holdTicks;
}

void SetStatusText(std::string_view text)
{
	SetStatusHold(text, 1200);
}

void UpdateStatusText()
{
	// A tick that gave no order (the hero is busy walking out the last one) must not replace the
	// line with a generic "walking": the previous sentence already says where and why.
	const std::string_view kind = orderKind != nullptr ? std::string_view(orderKind) : std::string_view {};
	const bool idle = kind.empty() || kind == "idle";
	if (idle) {
		if (statusLive[0] == '\0')
			std::snprintf(statusLive, sizeof(statusLive), "The descent begins");
		orderDetail[0] = '\0';
		return;
	}
	const StatusPhrase phrase = PhraseFor(kind);
	if (orderDetail[0] != '\0') {
		std::snprintf(statusLive, sizeof(statusLive), "%s %s", phrase.verb, orderDetail);
	} else {
		std::snprintf(statusLive, sizeof(statusLive), "%s %s", phrase.verb, phrase.fallback);
	}
	orderDetail[0] = '\0';
}



const std::deque<std::pair<std::string, UiFlags>> &ChronicleLines()
{
	return *ChronicleStore();
}

void NoteMoment(std::string_view text, UiFlags colour)
{
	std::string line(text);
	if (!line.empty() && line[0] >= 'a' && line[0] <= 'z')
		line[0] = static_cast<char>(line[0] - 'a' + 'A'); // chronicle lines are sentences
	auto *lines = ChronicleStore();
	lines->emplace_back(line, colour);
	while (lines->size() > 8) {
		lines->pop_front();
	}
	RecordEvent(line); // the log panel reads the same story, in the same colours
}

std::string FloorName(int level)
{
	const char *depth = "Cathedral";
	switch (GetLevelType(level)) {
	case DTYPE_TOWN:
		depth = "Tristram";
		break;
	case DTYPE_CATACOMBS:
		depth = "Catacombs";
		break;
	case DTYPE_CAVES:
		depth = "Caves";
		break;
	case DTYPE_HELL:
		depth = "Hell";
		break;
	case DTYPE_NEST:
		depth = "Nest";
		break;
	case DTYPE_CRYPT:
		depth = "Crypt";
		break;
	default:
		depth = "Cathedral";
		break;
	}
	if (level <= 0)
		return "Tristram";
	char line[64];
	std::snprintf(line, sizeof(line), "%s, level %d", depth, level);
	return line;
}

} // namespace devilution::bot
