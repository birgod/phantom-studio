#include "plugin/PhLinuxArchive.hpp"

#include "os/PhFilePath.hpp"
#include "os/PhProcess.hpp"

#include <string_view>

namespace fs = std::filesystem;

namespace {

// What it is to the shell: itself, whatever is in it.
std::string inQuotes(std::string_view text) {
  std::string out = "'";
  for (const char c : text)
    if (c == '\'')
      out += "'\\''";
    else
      out += c;
  return out + "'";
}

// Read to its end before it does anything: it may remove itself.
constexpr std::string_view kScript = R"sh(
home="$HOME/.local/opt/$id"
# As programs and folders are told by the system, where one of these is a link.
if [ -d "$home" ]; then home="$(cd "$home" && pwd -P)"; fi
entry="${XDG_DATA_HOME:-$HOME/.local/share}/applications/$id.desktop"
list=.installed-files

stop() {
  printf '%s\n' "$1" >&2
  exit 1
}

# A program that runs would go on with files that are not its own.
not_while_running() {
  for each in /proc/[0-9]*/exe; do
    if [ "$(readlink "$each" 2>/dev/null)" = "$home/$program" ]; then
      stop "$name is running. Close it, then try again."
    fi
  done
}

# What was installed and nothing else: whatever is there besides stays.
remove() {
  if [ -f "$home/$list" ]; then
    while IFS= read -r file; do
      rm -f -- "$home/$file"
    done < "$home/$list"
    rm -f -- "$home/$list"
    find "$home" -depth -type d -exec rmdir {} \; 2>/dev/null || true
  fi
  rm -f -- "$entry"
}

install() {
  here="$(cd "$(dirname "$0")" && pwd -P)"
  [ "$here" != "$home" ] || stop "$name is installed."
  remove
  mkdir -p "$home" "$(dirname "$entry")"
  (cd "$here" && find . ! -type d) > "$home/$list"
  cp -pRP "$here/." "$home/"
  # In a desktop entry $ and ` need a \ and that another; % is for arguments.
  command="$(printf '%s' "$home/$program" |
    sed -e 's/[$`]/\\\\&/g' -e 's/%/%%/g')"
  {
    printf '%s\n' '[Desktop Entry]' 'Type=Application' 'Version=1.0'
    printf 'Name=%s\n' "$name"
    printf 'Exec="%s"\n' "$command"
    [ -z "$icon" ] || printf 'Icon=%s\n' "$home/$icon"
    printf '%s\n' 'Terminal=false' 'Categories=AudioVideo;'
    printf 'StartupWMClass=%s\n' "$id"
  } > "$entry"
}

main() {
  case "${1:-}" in
  '')
    not_while_running
    install
    printf '%s\n' "$name is installed in $home and in the menu." \
      "To remove it: '$home/install.sh' --remove"
    ;;
  --remove)
    not_while_running
    remove
    printf '%s\n' "$name is removed. Its settings are kept."
    ;;
  *)
    stop "Usage: install.sh [--remove]"
    ;;
  esac
}

main "$@"
exit
)sh";

} // namespace

std::string phInstallScript(const PhExportedApp &app,
                            const std::string &program, bool hasIcon) {
  return "#!/bin/sh\n"
         "# Installs the application this is with for the user who runs it, "
         "with an entry\n"
         "# in the menu. With --remove it takes it away again.\n"
         "set -eu\n\nname=" +
         inQuotes(app.name) + "\nid=" + inQuotes(app.identifier()) +
         "\nprogram=" + inQuotes(program) +
         "\nicon=" + inQuotes(hasIcon ? kPhInstallIcon : "") +
         std::string(kScript);
}

std::string phMakeArchive(const fs::path &folder, const fs::path &file,
                          const std::string &tar) {
  return PhProcess::run(tar, {"-czf", PhFilePath::toUtf8(file), "-C",
                              PhFilePath::toUtf8(folder.parent_path()), "--",
                              PhFilePath::toUtf8(folder.filename())});
}
