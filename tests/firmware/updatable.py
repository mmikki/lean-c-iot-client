"""A device that is updated by the cloud (docs/api-design.md, section 40), for
test_update.py and test_update_trial.py."""

from __future__ import annotations

from chip import Chip, image
from conftest import FW, firmware
from system_conftest import MAINT, logged

OTHER = {"A": "B", "B": "A"}


def order(version: str, id: str = "u-42") -> dict:
    return {"op": "update", "id": id, "version": version}


def report(version: str, result: str, id: str = "u-42") -> dict:
    return {"id": id, "version": version, "result": result}


class Updatable:
    """A device as it left the factory, with 1.0.0 in place A."""

    def __init__(self, device, handler, cloud, journal, tmp_path, pieces, place="A", name="iotc_ref"):
        self.device, self.handler, self.cloud, self.journal = device, handler, cloud, journal
        self.tmp_path, self.pieces, self.runs = tmp_path, pieces, place
        self.name = name
        self.chip = Chip(tmp_path / "chip.bin")
        self.chip.put(place, self.signed("1.0.0", place, confirm=True))
        device.dut.flash(firmware("bootloader"))

    def signed(self, version: str, place: str, name: str | None = None, **options) -> bytes:
        """name: another build than the one it left the factory with."""
        return image(FW, self.tmp_path, name or self.name, place, version, **options)

    def offer(self, version: str, **options) -> bytes:
        """The cloud has this release for the place that doesn't run."""
        place = OTHER[self.runs]
        self.pieces.files[(version, place)] = data = self.signed(version, place, pad=False, **options)
        return data

    def begin(self, **settings) -> None:
        self.mark = self.journal.last_seq
        self.device.start(register=1, reg_ack_timeout=30000, flash_file=str(self.tmp_path / "flash.bin"),
                          chip_file=str(self.chip.path), orders_every=1, **settings)  # fmt: skip

    def start(self, result: str = "stored", **settings) -> dict:
        self.begin(**settings)
        return self.registered(result)

    def registered(self, result: str = "stored", timeout: float = 30) -> dict:
        """The next registration, answered, with maintenance subscribed."""
        registration = self.handler.registration(timeout)
        self.handler.ack(registration["req"], result, None if result == "stored" else "withdrawn")
        done = "app.registered" if result == "stored" else "app.registration_held"
        self.mark = logged(self.journal, done, self.mark, timeout=10).seq
        return registration["app"]

    def order(self, version: str, id: str = "u-42") -> None:
        self.cloud.publish(MAINT, order(version, id), qos=1)

    def update(self, version: str, result: str = "stored", id: str = "u-42") -> None:
        """Order it, and see it through its trial."""
        self.device.expected_restarts += 1
        self.order(version, id)
        assert self.registered(result) == {"version": version, "last_order": id,
                                           "update": report(version, "trial", id)}  # fmt: skip
        assert self.registered(result)["update"] == report(version, "installed", id)
        self.runs = OTHER[self.runs]


def refused(updatable, version: str, result: str = "refused", id: str = "u-42") -> None:
    """Reported, without a restart, and the old one untouched."""
    assert updatable.registered()["update"] == report(version, result, id)
    assert updatable.device.running
