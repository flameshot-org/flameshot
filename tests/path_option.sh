#!/usr/bin/env sh

# Before running the script make sure a flameshot daemon with a matching version
# is running

# The first argument to this script is a path to the flameshot executable
[ -n "$1" ] && flameshot="$1" || flameshot='flameshot'

# TODO Before proper stderr logging is implemented, you will have to look at the
# system notifications

rm -rf /tmp/flameshot_path_test 2>/dev/null
mkdir -p /tmp/flameshot_path_test
cd /tmp/flameshot_path_test

echo ">> Nonexistent directory. This command should give an invalid path error."
"$flameshot" screen --number 0 -p blah/blah

sleep 2
echo ">> The output file is specified relative to PWD"
if ! "$flameshot" screen --number 0 -p relative.png || [ ! -s relative.png ]; then
    echo "Expected a successful capture and a nonempty output file" >&2
    exit 1
fi

sleep 2
echo ">> A filename exceeding the filesystem limit should fail"
name_max=$(getconf NAME_MAX .) || exit 1
long_name=$(printf '%0*d.png' "$name_max" 0)
if "$flameshot" screen --number 0 -p "./$long_name"; then
    echo "Expected a nonzero exit status for a failed save" >&2
    exit 1
fi

sleep 2
echo ">> Absolute paths work too"
"$flameshot" screen --number 0 -p /tmp/flameshot_path_test/absolute.png

sleep 2
mkdir subdir
echo ">> Redundancy in the path will be removed"
"$flameshot" screen --number 0 -p /tmp/flameshot_path_test/subdir/..///redundancy_removed.png

sleep 2
echo ">> If the destination is a directory, the file name is generated from strf from the config"
"$flameshot" screen --number 0 -p ./

sleep 2
echo ">> If the output file has no suffix, it will be added (png)"
"$flameshot" screen --number 0 -p /tmp/flameshot_path_test/without_suffix

sleep 2
echo ">> Other suffixes are supported, and the image format will match it"
"$flameshot" screen --number 0 -p /tmp/flameshot_path_test/jpg_suffix.jpg

sleep 2
echo ">> If the destination path exists, it will have _NUM appended to the base name"
"$flameshot" screen --number 0 -p /tmp/flameshot_path_test/absolute.png

sleep 2
echo ">> Same thing again but without specifying a suffix"
"$flameshot" screen --number 0 -p /tmp/flameshot_path_test/absolute

sleep 2
