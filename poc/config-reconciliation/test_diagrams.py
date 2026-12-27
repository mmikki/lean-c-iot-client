"""The diagrams' scenarios run, keep the invariants, and make diagrams."""

import json

import pytest

from diagrams import SCENARIOS, WORDS, html_pages, mermaid


@pytest.mark.parametrize("scenario", SCENARIOS, ids=lambda s: s.__name__)
def test_each_scenario_keeps_the_invariants_and_draws(scenario):
    w = scenario()
    w.check(settled=False)
    text = mermaid(w.trace)
    assert text.startswith("sequenceDiagram") and "->>" in text and ";" not in text
    assert "register" not in text                 # the simple model's, not drawn


def test_the_pages_are_drawn_by_the_harness(tmp_path):
    html_pages(str(tmp_path))
    index = (tmp_path / "index.html").read_text()
    for scenario in SCENARIOS:
        page = (tmp_path / f"{scenario.__name__}.html").read_text()
        data = json.loads(page.split('id="seq-data">')[1].split("</script>")[0])
        assert data["words"] == WORDS and data["steps"]
        assert "".join(data["source"]["lines"]).startswith(f"def {scenario.__name__}(")
        assert f'href="{scenario.__name__}.html"' in index
