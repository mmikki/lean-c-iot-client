"""The diagrams' scenarios run, keep the invariants, and make diagrams."""

import pytest

from diagrams import SCENARIOS, mermaid


@pytest.mark.parametrize("scenario", SCENARIOS, ids=lambda s: s.__name__)
def test_each_scenario_keeps_the_invariants_and_draws(scenario):
    w = scenario()
    w.check(settled=False)
    text = mermaid(w.trace)
    assert text.startswith("sequenceDiagram") and "->>" in text and ";" not in text
    assert "register" not in text                 # the simple model's, not drawn
