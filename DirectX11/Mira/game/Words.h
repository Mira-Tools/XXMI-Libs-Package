#pragma once

// Names of classes, widgets and files as the words they are made of. Nothing
// is known about the names a game gives, so features look for words in them:
// "WBP_MiniMapView_C" is wbp, mini, map, view and c.

#include <initializer_list>
#include <string>
#include <string_view>

namespace Mira::Game {

class Words {
	std::string split = " ", plain;

	static bool Upper(char c) { return c >= 'A' && c <= 'Z'; }
	static bool Lower(char c) { return c >= 'a' && c <= 'z'; }

public:
	explicit Words(std::string_view name)
	{
		for (size_t i = 0; i < name.size(); ++i) {
			const char c = name[i];
			if (!Upper(c) && !Lower(c)) {
				if (split.back() != ' ')
					split += ' ';
				continue;
			}
			// MiniMap, and the B of HPBar:
			const bool starts = Upper(c) && i && (Lower(name[i - 1]) || (Upper(name[i - 1]) && i + 1 < name.size() && Lower(name[i + 1])));
			if (starts && split.back() != ' ')
				split += ' ';
			const char lower = Upper(c) ? char(c + 32) : c;
			split += lower;
			plain += lower;
		}
		split += ' ';
	}

	// Lower-case words in a row, each whole. "mini map" also takes "minimap".
	bool Has(std::string_view phrase) const
	{
		if (split.find(' ' + std::string(phrase) + ' ') != split.npos)
			return true;
		if (phrase.find(' ') == phrase.npos)
			return false;
		std::string joined(1, ' ');
		for (const char c : phrase)
			if (c != ' ')
				joined += c;
		return split.find(joined + ' ') != split.npos;
	}
	bool HasAny(std::initializer_list<std::string_view> phrases) const
	{
		for (const auto phrase : phrases)
			if (Has(phrase))
				return true;
		return false;
	}
	// Anywhere, also inside of other words: for what must not be missed.
	bool Holds(std::string_view letters) const { return plain.find(letters) != plain.npos; }
};

// What has to do with a fight is left alone everywhere, so this is generous.
// Short words have to stand alone, or "hp" would be found in "sharp".
inline bool IsCombat(const Words &words)
{
	for (const auto part : {"battle", "combat", "fight", "enemy", "enemies", "monster", "boss", "health", "stamina", "skill", "cooldown", "ultimate",
		"warning", "danger", "toughness", "damage", "buff", "weakness", "parry", "dodge", "execut"})
		if (words.Holds(part))
			return true;
	return words.HasAny({"hp", "mp", "sp", "cd", "blood", "strength", "endurance", "energy", "lock", "target", "aim", "hit", "attack", "atk", "mst", "mon",
		"warn", "alert", "alarm", "indicator", "range", "telegraph", "tough", "shield", "life"});
}

}
