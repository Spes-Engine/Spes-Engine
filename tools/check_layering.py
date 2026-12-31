#!/usr/bin/env python3
"""Checks that engine modules only include headers from modules they may depend on.

Edit ALLOWED_DEPENDENCIES when the architecture rules change (see CONTRIBUTING.md).
Every directory under engine/ must be listed here, so new modules are registered on purpose.
"""

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent

ALLOWED_DEPENDENCIES = {
    "core": set(),
    "math": {"core"},
    "platform": {"core", "math"},
    "rhi": {"core", "math"},
    "rhi_vulkan": {"core", "math", "rhi"},
    "rhi_metal": {"core", "math", "rhi"},
    "rhi_backend": {"core", "math", "rhi", "rhi_vulkan", "rhi_metal"},
    "shader": {"core"},
    "assets": {"core", "math", "platform"},
    "scene": {"core", "math", "platform"},
    "render": {"core", "math", "rhi", "assets", "shader"},
    "runtime": {"core", "math", "platform", "rhi", "render", "assets", "scene"},
    "capi": {"core", "math", "platform", "rhi", "render", "assets", "scene", "runtime"},
    "editor": {"core", "math", "platform", "rhi", "rhi_backend", "rhi_vulkan", "render", "assets", "scene", "runtime", "shader"},
}

SOURCE_SUFFIXES = {".h", ".hpp", ".inl", ".cpp", ".cc", ".cxx", ".mm", ".in"}
INCLUDE_RE = re.compile(r'^\s*#\s*include\s*[<"]spes/([A-Za-z0-9_]+)/')


def main() -> int:
    errors = []
    engine_dir = ROOT / "engine"

    for module_dir in sorted(p for p in engine_dir.iterdir() if p.is_dir()):
        module = module_dir.name
        if module not in ALLOWED_DEPENDENCIES:
            errors.append(f"engine/{module}: module is not registered in tools/check_layering.py")
            continue

        allowed = ALLOWED_DEPENDENCIES[module] | {module}
        for path in sorted(module_dir.rglob("*")):
            if not path.is_file() or path.suffix not in SOURCE_SUFFIXES:
                continue
            for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
                match = INCLUDE_RE.match(line)
                if match and match.group(1) not in allowed:
                    relative = path.relative_to(ROOT)
                    errors.append(
                        f"{relative}:{number}: module '{module}' must not include "
                        f"'spes/{match.group(1)}/' ({line.strip()})"
                    )

    if errors:
        print("Layering violations found:\n")
        print("\n".join(errors))
        return 1

    print("Layering check passed.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
