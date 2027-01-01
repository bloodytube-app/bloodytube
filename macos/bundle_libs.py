import pathlib
import re
import shutil
import subprocess
import sys


def run(*args):
    return subprocess.run(args, check=True, capture_output=True, text=True).stdout


def links(path):
    return [line.split()[0] for line in run("otool", "-L", str(path)).splitlines()[1:]]


def locate(link, source, ours):
    if link.startswith(("/usr/lib/", "/System/")):
        return None
    lib = ours / link.split("/")[-1]
    for found in (lib, pathlib.Path(link)):
        if found.is_absolute() and found.exists():
            return found.resolve()
    sys.exit(f"{source.name} needs {link}, which is not in {ours}")


def min_macos(path):
    found = re.search(r"minos (\d+)\.(\d+)", run("otool", "-l", str(path)))
    return (int(found[1]), int(found[2])) if found else (0, 0)


def drop_rpaths(path):
    for rpath in re.findall(r"cmd LC_RPATH\n.*\n\s+path (.+) \(offset", run("otool", "-l", str(path))):
        run("install_name_tool", "-delete_rpath", rpath, str(path))


def main():
    binary, libs, ours = map(pathlib.Path, sys.argv[1:4])
    libs.mkdir(parents=True, exist_ok=True)
    todo, done, newest = [(binary, binary)], set(), min_macos(binary)
    while todo:
        source, copy = todo.pop()
        for link in links(source):
            lib = locate(link, source, ours)
            if lib is None or lib == source:
                continue
            name = link.split("/")[-1]
            run("install_name_tool", "-change", link, f"@executable_path/../Frameworks/{name}", str(copy))
            if name in done:
                continue
            done.add(name)
            target = libs / name
            shutil.copy(lib, target)
            target.chmod(0o755)
            run("install_name_tool", "-id", f"@executable_path/../Frameworks/{name}", str(target))
            newest = max(newest, min_macos(lib))
            todo.append((lib, target))
        drop_rpaths(copy)
    print(f"{newest[0]}.{newest[1]}")


main()
