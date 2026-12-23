"""A pytest plugin for tests that run in parts at the same time:
scripts/device-tests.sh loads it (-p parts)."""

from __future__ import annotations

import os
from collections.abc import Iterator
from pathlib import Path

import pytest


def pytest_runtestloop(session: pytest.Session) -> bool | None:
    """IOTC_TAKEN names an empty folder that parts running at the same time
    share: each takes the next test that none has (scripts/device-tests.sh)."""
    taken = os.environ.get("IOTC_TAKEN")
    if not taken or session.config.option.collectonly or session.testsfailed:
        return None  # pytest's own loop

    def mine() -> Iterator[pytest.Item]:
        for n, item in enumerate(session.items):
            try:
                with (Path(taken) / str(n)).open("x") as f:
                    f.write(item.nodeid + "\n")
            except FileExistsError:
                continue  # another part's
            yield item

    tests = mine()
    item = next(tests, None)
    while item is not None:
        after = next(tests, None)  # pytest keeps the fixtures that this one shares
        session.config.hook.pytest_runtest_protocol(item=item, nextitem=after)
        if session.shouldfail or session.shouldstop:
            raise session.Interrupted(session.shouldfail or session.shouldstop)
        item = after
    return True
