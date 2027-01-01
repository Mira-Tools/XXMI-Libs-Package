#include "HackerDevice.h"

#include <functional>
#include <memory_resource>
#include <string_view>

void FlagConfigReload(HackerDevice *device, void *private_data);
void ToggleInput(HackerDevice *device, void *private_data);
void LoadConfigFile();
void ReloadConfig(HackerDevice *device);
void RegisterUnknownSetting(const wchar_t* name, float value);
class CommandListVariable;
void MarkPersistentVariableDirty(CommandListVariable* var);
void ResetPersistentTracking();
void ResetActivityChannel();
void InitializeActivityChannel();
void PublishActivityChannel();
bool SavePersistentSettings(bool force = false, bool incremental = false);

// A line is not a copy but three pieces of the text of the script, which is kept
// for as long as the sections are. Whatever follows a piece there is whitespace,
// an equals sign or the end of the text, so a number in it may be read up to
// what is not part of it, but it does not end with a null character.
struct IniLine {
	// Same syntax as std::pair, whitespace stripped around each:
	std::wstring_view first;
	std::wstring_view second;

	// For when we don't want whitespace around the equals sign stripped,
	// or when there is no equals sign (whitespace at the start and end of
	// the whole line is still stripped):
	std::wstring_view raw_line;

	// Namespaced sections can determine the namespace from the section as
	// a whole, but global sections like [Present] can have lines from many
	// different namespaces, so each line stores the namespace it came from
	// to resolve references within the namespace:
	const wstring *ini_namespace;

	// Recursively loaded config files are permitted to override values
	// from the main d3dx.ini. Otherwise the first line with a key counts:
	bool overrides;
};

// Whereas settings within a section are in the same order they were in the ini
// file. This will become more important as shader overrides gains more
// functionality and dependencies between different features form:
typedef std::pmr::vector<IniLine> IniSectionVector;

template<typename T>
struct IniValueTypeName
{
	static constexpr const wchar_t* value = L"value";
};

template<>
struct IniValueTypeName<float>
{
	static constexpr const wchar_t* value = L"floating-point";
};

template<>
struct IniValueTypeName<int>
{
	static constexpr const wchar_t* value = L"integer";
};

template<>
struct IniValueTypeName<bool>
{
	static constexpr const wchar_t* value = L"boolean";
};

void GetIniSection(IniSectionVector **key_vals, const wchar_t *section);
int GetIniInt(const wchar_t *section, const wchar_t *key, int def, bool *found, bool warn=true);
bool GetIniBool(const wchar_t *section, const wchar_t *key, bool def, bool *found, bool warn=true);
float GetIniFloat(const wchar_t *section, const wchar_t *key, float def, bool *found);
bool TryParseFloatLiteral(const wstring &val, float &out);
float WcstofWithInfinity(const wchar_t *str, wchar_t **end);
int GetIniString(const wchar_t *section, const wchar_t *key, const wchar_t *def,
		 wchar_t *ret, unsigned size);
bool GetIniString(const wchar_t *section, const wchar_t *key, const wchar_t *def, std::string *ret);
int GetIniStringAndLog(const wchar_t *section, const wchar_t *key, const wchar_t *def,
		 wchar_t *ret, unsigned size);
template <class T1, class T2>
T2 GetIniEnumClass(const wchar_t *section, const wchar_t *key, T2 def, bool *found,
		struct EnumName_t<T1, T2> *enum_names);

bool ParseBinaryLiterals(std::wstring_view input, size_t start, uint64_t& out, size_t& length);

inline wchar_t ascii_tolower(wchar_t c);
bool get_namespaced_section_name_lower(const wstring *section, const wstring *ini_namespace, wstring *ret);
bool get_section_namespace(const wchar_t *section, wstring *ret);
bool get_section_path(const wchar_t *section, wstring *ret);
// By its place among the loaded ones, or Mira::NoScript for a section like [Present] that several add to:
uint32_t get_section_script(const wchar_t *section);
// All sections of a kind, with the path of the ini file each is from and the namespace it is in.
void for_each_ini_section(const wchar_t *prefix, const std::function<void(const wstring &section, const wstring &path, const wstring &ini_namespace, const IniSectionVector &lines)> &visit);
wstring get_namespaced_var_name_lower(const wstring& low_name, const wstring* ini_namespace);
void get_namespaced_var_name_lower(const wstring& low_name, const wstring* ini_namespace, wstring *ret);

CommandListVariable* RegisterGlobalVariable(wstring& name, float* fval, VariableFlags flags);
