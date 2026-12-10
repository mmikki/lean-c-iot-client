"""7a: the board, FreeRTOS and the compact log, before any of the client."""

import pytest


@pytest.mark.needs("exit")

def test_freertos_starts_and_the_log_contract_comes_first(boot):
    boot.start()

    boot.wait_for_log("log.contract", version=1, timeout=10)
    boot.wait_for_exit(timeout=10, code=0)
