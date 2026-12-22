"""Seed 47 GEE authentication fixtures."""

from contextlib import redirect_stderr, redirect_stdout
from io import StringIO
import sys
import unittest

from python.seed47 import gee


class FakeEE:
    def __init__(self, errors, authenticate_error=None):
        self.errors = list(errors)
        self.authenticate_error = authenticate_error
        self.initialize_calls = []
        self.authenticate_calls = 0

    def Initialize(self, **options):
        self.initialize_calls.append(options)
        print("mock initialization token", file=sys.stderr)
        if self.errors:
            raise self.errors.pop(0)

    def Authenticate(self, **options):
        self.authenticate_calls += 1
        print("visit the authorization page")
        print("mock authorization URL", file=sys.stderr)
        if self.authenticate_error is not None:
            raise self.authenticate_error


class ForbiddenError(Exception):
    def __init__(self, message):
        super().__init__(message)
        self.resp = type("Response", (), {"status": 403})()


class GeeAuthenticationTests(unittest.TestCase):
    def test_missing_credentials_authenticate_then_continue(self):
        fake = FakeEE([RuntimeError("Please authorize access to your Earth Engine account")])
        progress = []
        stdout = StringIO()

        with redirect_stdout(stdout), redirect_stderr(StringIO()) as stderr:
            gee._initialize_ee(fake, "demo-project", object(), lambda stage, percent: progress.append(stage))

        self.assertEqual(len(fake.initialize_calls), 2)
        self.assertEqual(fake.authenticate_calls, 1)
        self.assertEqual(progress, ["gee_auth", "gee_initialize"])
        self.assertEqual(stdout.getvalue(), "")
        self.assertEqual(stderr.getvalue(), "")

    def test_project_permission_error_does_not_start_login(self):
        fake = FakeEE([ForbiddenError("caller does not have permission")])

        with self.assertRaises(gee.GeeError) as caught:
            gee._initialize_ee(fake, "demo-project", object(), lambda stage, percent: None)

        self.assertEqual(caught.exception.code, "gee_auth_failed")
        self.assertEqual(fake.authenticate_calls, 0)

    def test_transient_initialize_failure_is_retryable(self):
        fake = FakeEE([TimeoutError("network timeout")])

        with self.assertRaises(gee.GeeError) as caught:
            gee._initialize_ee(fake, "demo-project", object(), lambda stage, percent: None)

        self.assertEqual(caught.exception.code, "gee_initialize_failed")
        self.assertEqual(fake.authenticate_calls, 0)

    def test_failed_login_is_reported(self):
        fake = FakeEE(
            [RuntimeError("authorization is required")],
            authenticate_error=RuntimeError("browser login cancelled"),
        )

        with redirect_stderr(StringIO()):
            with self.assertRaises(gee.GeeError) as caught:
                gee._initialize_ee(fake, "demo-project", object(), lambda stage, percent: None)

        self.assertEqual(caught.exception.code, "gee_auth_failed")
        self.assertEqual(fake.authenticate_calls, 1)


if __name__ == "__main__":
    unittest.main()
