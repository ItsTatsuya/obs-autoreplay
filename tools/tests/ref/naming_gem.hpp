#pragma once
#include <QDateTime>
#include <QList>
#include <QString>
#include <QStringList>

// Clip naming: pattern parsing and expansion. Depends only on QtCore so the controller and the settings page
// can share it. Patterns are plain text with {key} / {key:lower} / {key:upper} tokens.
namespace NamingGem {

struct NameContext {
	QString game; // "Desktop" when no game
	QString type; // Replay | Clip | Recording | Screenshot
	QDateTime when;
	int lenSec = -1; // clip length, unknown when < 0
	double fps = 0;
	int width = 0, height = 0;
};

// A folder and a file name pattern.
struct Patterns {
	QString folder, file;
};

struct Preset {
	const char *id;
	const char *title;
	const char *folder;
	const char *file;
};
const QList<Preset> &presets();

// A pattern split into literal text and tokens.
struct Part {
	bool token = false;
	QString text; // literal text
	QString key;  // token key
	QString mod;  // "", "lower" or "upper"
};
QList<Part> parse(const QString &pattern);
QString tokenText(const QString &key, const QString &mod); // "{game:lower}"
bool usesToken(const QString &pattern, const QString &key);
bool hasCaseOption(const QString &key); // game, type, month and weekday names

QStringList mainTokens(); // the quick insert buttons
QStringList moreTokens(); // the "More" menu
QString tokenTitle(const QString &key);                        // "Year (26)"
QString pillLabel(const QString &key, const QString &mod);     // text shown on a pill
QString tokenValue(const QString &key, const QString &mod, const NameContext &ctx);

// Characters that Windows file names cannot contain (and that are replaced with "_")
bool hasInvalidChars(const QString &literal, bool allowBackslash);

struct Result {
	QStringList folders; // relative folder levels, already sanitized, none empty
	QString file;        // file base name without extension
};
Result expand(const QString &folderPattern, const QString &filePattern, const NameContext &ctx);

// The {game} value for a hooked window: its title (or exe without .exe) made safe for a file name, max 60
// characters; "Game" when nothing usable is left.
QString gameName(const QString &title, const QString &exe);

} // namespace Naming
