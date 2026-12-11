"""Choose a PS4 major.minor version newer than the baseline and existing app tags."""
import os
import re
import subprocess


def build_version(run_number, tags):
    if run_number < 1:
        raise ValueError("The Actions run number must be positive")
    # Each new run advances the version, including PR builds. Reruns keep their run number.
    number = 122 + run_number
    for tag in tags:
        match = re.fullmatch(r"v?([0-9]{1,2})\.([0-9]{1,2})", tag)
        if match:
            major, minor = map(int, match.groups())
            number = max(number, major * 100 + minor + 1)
    if number > 9999:
        raise ValueError("Build version exceeds the PS4 package limit of 99.99")
    return f"{number // 100}.{number % 100:02d}"


def display_version(version, run_number, release):
    return version if release else f"{version}-run{run_number}"


if __name__ == "__main__":
    tags = subprocess.check_output(["git", "tag", "--list"], text=True).splitlines()
    version = build_version(int(os.environ["GITHUB_RUN_NUMBER"]), tags)
    display = display_version(version, int(os.environ["GITHUB_RUN_NUMBER"]),
                              os.environ.get("RELEASE_BUILD") == "true")
    with open(os.environ["GITHUB_ENV"], "a", encoding="utf-8") as env_file:
        env_file.write(f"GARLIC_VERSION={version}\n")
        env_file.write(f"GARLIC_DISPLAY_VERSION={display}\n")
    print(f"Package version: {version}; app version: {display}")
