import math
import pathlib
import unittest

from arclab import Lab, ScenarioError

ROOT = pathlib.Path(__file__).resolve().parents[2]
TANK = (
    "run 10 s\nrecord every 1 s\nparam tau = 5 s\nstate x = 1 rate -x / tau\nmeasure low = min(x)\nexpect low < 0.5\n"
)


class LabTest(unittest.TestCase):
    def test_golden(self) -> None:
        for line in (ROOT / "engine/tests/golden.txt").read_text().splitlines():
            want, name = line.split()
            with Lab((ROOT / "scenarios" / name).read_text()) as lab:
                self.assertEqual(lab.run().report()["digest"], want, name)

    def test_values(self) -> None:
        lab = Lab(TANK, {"tau": "2 s"}).run()
        self.assertAlmostEqual(lab.measures()["low"], math.exp(-5), places=9)
        self.assertEqual(Lab(TANK, {"tau": 2.0}).run().report()["digest"], lab.report()["digest"])
        self.assertEqual(len(lab.rows), 11)
        self.assertAlmostEqual(lab.column("x")[2], math.exp(-1), places=9)
        self.assertTrue(lab.held())

    def test_rewind(self) -> None:
        lab = Lab(TANK).run(4.0)
        image = lab.save()
        digest = lab.run().report()["digest"]
        lab.restore(image)
        self.assertEqual((lab.now, len(lab.rows)), (4.0, 5))
        lab.run()
        self.assertEqual((lab.report()["digest"], len(lab.rows)), (digest, 11))
        with self.assertRaises(ValueError):
            lab.restore(image[:-3])

    def test_errors(self) -> None:
        for source, values in ((TANK, {"tua": "2 s"}), (TANK, {"tau": "2 m"}), ("state x = 1 rate 1\n", {})):
            with self.assertRaises(ScenarioError):
                Lab(source, values)
        lab = Lab(TANK)
        with self.assertRaises(KeyError):
            lab.get("nope")
        lab.close()
        with self.assertRaises(ValueError):
            lab.run()


if __name__ == "__main__":
    unittest.main()
