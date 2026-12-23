STEPS = ("build", "package", "test", "features")


def runs_of(history, name):
    runs, start = [], None
    for attempt, jobs in enumerate(history, 1):
        for job in jobs:
            if job["name"] != name and not job["name"].startswith(f"{name} ("):
                continue
            if job["started_at"] != start and job["conclusion"] != "skipped":
                runs.append((attempt, job["conclusion"]))
            start = job["started_at"]
    return runs


def faults(host, history, packaged, tested, part="test"):
    tests = "tests" if part == "test" else part
    newest = []
    for step in ("build", "package", part):
        runs = runs_of(history, f"{host} / {step}")
        if not runs:
            return [f"no {step} job ran"]
        attempt, conclusion = runs[-1]
        if conclusion != "success":
            return [f"the newest {step} job, of attempt {attempt}, is {conclusion!r}"]
        newest.append(attempt)
    build, package, test = newest
    found = []
    if package < build:
        found.append(f"the package of attempt {package} is older than the build of attempt {build}")
    if test < package:
        found.append(f"the {tests} of attempt {test} are older than the package of attempt {package}")
    if type(packaged) is not int or packaged != package:
        found.append(f"the package is of attempt {packaged!r}, and the newest is of attempt {package}")
    if type(tested) is not int or tested != test:
        found.append(f"the results are of attempt {tested!r}, and the newest {tests} are of attempt {test}")
    return found


def newest(host, history):
    runs = [runs_of(history, f"{host} / {step}") for step in STEPS]
    return " / ".join(str(run[-1][0]) if run else "none" for run in runs)


def repeated(history):
    lines = []
    for name in sorted({job["name"].partition(" (")[0] for jobs in history for job in jobs}):
        runs = runs_of(history, name)
        if len(runs) > 1:
            lines.append(f"{name}: " + ", ".join(f"{conclusion or 'unfinished'} in attempt {attempt}" for attempt, conclusion in runs))
    return lines
