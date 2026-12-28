"""Select guest tests before creating disks or extracting a LiveCD."""
from pathlib import Path


def select_tests(parser, tests, paths, argv=None):
    parser.add_argument("--list", action="store_true", help="list test names without starting a VM")
    parser.add_argument("--only", help="comma-separated test names")
    for name in paths:
        parser.add_argument("--" + name, type=Path)
    args = parser.parse_args(argv)
    names = [t[0] for t in tests]
    if args.list:
        print("\n".join(names))
        parser.exit()
    if args.only is not None:
        wanted = {s.strip() for s in args.only.split(",")}
        unknown = wanted.difference(names)
        if unknown:
            parser.error(f"unknown tests {sorted(unknown)} (see --list)")
        tests = [t for t in tests if t[0] in wanted]
    missing = ["--" + name for name in paths if getattr(args, name) is None]
    if missing:
        parser.error("required for a run: " + ", ".join(missing))
    return args, tests
