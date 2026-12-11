#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""Defensive gateway unit tests: no hardware, network or output files."""
import sys
sys.dont_write_bytecode = True
import collections
import importlib.util
import io
from pathlib import Path
import queue
import socket
import subprocess
import threading
import time
import unittest
from unittest.mock import Mock, patch

spec = importlib.util.spec_from_file_location(
    "remote_gateway", Path(__file__).resolve().parents[1] / "remote/gateway.py")
gateway = importlib.util.module_from_spec(spec)
spec.loader.exec_module(gateway)


class AgentStub:
    def __init__(self):
        self.dead = False
        self.calls = []
        self.close_result = {"ok": True}
        self.close_hook = lambda: None

    def call(self, body):
        self.calls.append(body)
        if body["op"] == "close":
            self.close_hook()
            if isinstance(self.close_result, Exception):
                raise self.close_result
            return self.close_result
        return {"ok": True}

    def stop(self):
        self.dead = True


class LeaseTests(unittest.TestCase):
    def setUp(self):
        self.agent = AgentStub()
        # Control supervisor ticks explicitly; unit tests do not depend on timeouts.
        with patch.object(threading.Thread, "start"):
            self.bridge = gateway.Gateway(self.agent)
        self.client = "a" * 64
        self.nonce = self.bridge.perform(self.client, "/api/claim", {})["lease"]

    def tearDown(self):
        self.bridge.stop()

    def perform(self, path, body=None, nonce=None):
        return self.bridge.perform(self.client, path, body or {},
                                   self.nonce if nonce is None else nonce)

    def rejected(self, status, callback):
        with self.assertRaises(gateway.Failure) as raised:
            callback()
        self.assertEqual(raised.exception.status, status)

    def tick(self):
        with patch.object(self.bridge.stopping, "wait", side_effect=[False, True]):
            self.bridge._supervise()

    def test_close_must_be_confirmed_on_all_transition_paths(self):
        for path in ("/api/claim", "/api/release", "/api/request", "supervisor"):
            for result in ({"ok": False}, gateway.Failure(503, "Unavailable")):
                with self.subTest(path=path, result=result):
                    self.setUp()
                    self.agent.close_result = result
                    if path == "supervisor":
                        self.bridge.last_seen = time.monotonic() - 60
                        self.tick()
                    else:
                        body = {"op": "close"} if path == "/api/request" else {}
                        self.rejected(503, lambda: self.perform(path, body))
                    self.assertTrue(self.agent.dead)
                    self.assertTrue(self.bridge.unavailable)
                    self.assertEqual(self.bridge.owner, self.client)
                    self.rejected(503, lambda: self.perform("/api/claim"))

    def test_reclaim_rotates_nonce_and_rejects_old_operations(self):
        old = self.nonce
        self.nonce = self.perform("/api/claim")["lease"]
        self.assertNotEqual(self.nonce, old)
        before = len(self.agent.calls)
        for path, body in (("/api/request", {"op": "send", "data": "AA=="}),
                           ("/api/events", {"after": 0}), ("/api/release", {})):
            for invalid in (old, ""):
                self.rejected(409, lambda: self.perform(path, body, invalid))
        self.assertEqual(len(self.agent.calls), before)
        self.assertTrue(self.perform("/api/request", {"op": "devices"})["ok"])

    def test_expired_request_cannot_renew_before_supervisor(self):
        self.bridge.last_seen = time.monotonic() - 60
        seen = self.bridge.last_seen
        for path in ("/api/events", "/api/request", "/api/claim"):
            self.rejected(409, lambda: self.perform(path, {"op": "devices"}
                          if path == "/api/request" else {}))
        self.assertEqual(self.bridge.last_seen, seen)
        self.assertTrue(self.bridge.closing)
        self.tick()
        self.assertIsNone(self.bridge.owner)
        self.assertEqual(self.agent.calls[-1], {"op": "close"})
        self.assertTrue(self.perform("/api/claim")["ok"])

    def test_poll_cannot_renew_while_supervisor_closes(self):
        self.bridge.last_seen = time.monotonic() - 60
        self.agent.close_hook = lambda: self.rejected(
            409, lambda: self.perform("/api/events"))
        self.tick()
        self.assertIsNone(self.bridge.owner)

    def test_poll_checks_deadline_again_after_wait(self):
        def elapsed(*args, **kwargs):
            self.bridge.last_seen = time.monotonic() - 60
            return True

        with patch.object(self.bridge.condition, "wait_for", side_effect=elapsed):
            self.rejected(409, lambda: self.perform("/api/events"))
        self.assertTrue(self.bridge.needs_close)

    def test_overflow_close_handles_expiry_during_confirmation(self):
        self.bridge.event_limit = 1
        self.bridge.event({"event": "done"})

        def expire_during_close():
            self.bridge.last_seen = time.monotonic() - 60
            self.rejected(409, lambda: self.perform("/api/events"))

        self.agent.close_hook = expire_during_close
        self.tick()
        self.assertIsNone(self.bridge.owner)
        self.assertFalse(self.bridge.closing)

    def test_large_bounded_event_advances_cursor(self):
        value = {"event": "status", "message": "界" * 50000}
        self.bridge.event(value)
        first = self.perform("/api/events")
        self.assertEqual(first["events"][0]["message"], value["message"])
        self.assertEqual(first["events"][-1]["seq"], 1)
        self.bridge.event({"event": "done"})
        second = self.perform("/api/events", {"after": 1})
        self.assertEqual(second["events"][0]["seq"], 2)
        self.assertEqual(self.bridge.acknowledged, 1)

    def test_event_above_hard_bound_faults_explicitly(self):
        self.bridge.event({"event": "status", "message": "A" * gateway.EVENT_ITEM_LIMIT})
        self.assertTrue(self.bridge.needs_close)
        self.assertIsNotNone(self.bridge.fault)
        self.assertEqual(list(self.bridge.events), [])

    def test_health_is_independent_of_owner(self):
        self.perform("/api/release")
        self.bridge.event({"event": "gateway-error", "message": "Unavailable"})
        self.rejected(503, lambda: self.perform("/api/claim"))
        self.bridge.unavailable = False
        self.agent.dead = True
        self.rejected(503, lambda: self.perform("/api/claim"))

    def test_reclaim_wakes_previous_poll(self):
        result = []
        old = self.nonce

        def poll():
            try:
                self.perform("/api/events", nonce=old)
            except gateway.Failure as error:
                result.append(error.status)

        reader = threading.Thread(target=poll)
        reader.start()
        try:
            # Acquiring condition ensures polling has either begun or can be
            # rejected by the new nonce, without relying on sleep scheduling.
            self.nonce = self.perform("/api/claim")["lease"]
        finally:
            reader.join(timeout=2)
        self.assertFalse(reader.is_alive())
        self.assertEqual(result, [409])


class ProcessTests(unittest.TestCase):
    def make_agent(self):
        agent = gateway.Agent.__new__(gateway.Agent)
        agent.condition = threading.Condition()
        agent.dead, agent.teardown = False, None
        agent.callback = Mock()
        agent.process = Mock()
        agent.process.poll.return_value = None
        agent.reader, agent.writer = Mock(), Mock()
        return agent

    def test_failure_and_stop_share_one_terminate_and_reap(self):
        agent = self.make_agent()
        agent._failed()
        agent._failed()
        agent.stop()
        agent.process.terminate.assert_called_once()
        agent.process.wait.assert_called_once_with(timeout=2)
        agent.callback.assert_called_once()
        self.assertTrue(agent.dead)

    def test_writer_failure_uses_shared_teardown(self):
        agent = self.make_agent()
        agent.writes = queue.Queue()
        agent.writes.put(b"ordinary command\n")
        agent.process.stdin.write.side_effect = BrokenPipeError()
        agent._write()
        agent.stop()
        agent.process.terminate.assert_called_once()
        agent.process.wait.assert_called_once_with(timeout=2)

    def test_termination_timeout_kills_and_reaps(self):
        agent = self.make_agent()
        agent.process.wait.side_effect = [subprocess.TimeoutExpired("agent", 2), 0]
        agent.stop()
        agent.process.kill.assert_called_once()
        self.assertEqual(agent.process.wait.call_count, 2)


class HTTPPolicyTests(unittest.TestCase):
    def test_authenticated_budget_is_independent(self):
        server = gateway.Server.__new__(gateway.Server)
        server.rate_lock = threading.Lock()
        server.rate, server.unauthenticated_rate = collections.deque(), collections.deque()
        for _ in range(600):
            self.assertTrue(server.allow_request(authenticated=False))
        self.assertFalse(server.allow_request(authenticated=False))
        self.assertTrue(server.allow_request())
        self.assertEqual(len(server.rate), 1)

    def test_receive_deadline_shutdown_and_cleanup(self):
        handler = gateway.Handler.__new__(gateway.Handler)
        handler.connection = Mock()
        with patch.object(gateway.BaseHTTPRequestHandler, "setup"), \
                patch.object(gateway.BaseHTTPRequestHandler, "finish"), \
                patch.object(threading, "Timer") as timer:
            handler.setup()
            timer.assert_called_once_with(gateway.REQUEST_TIMEOUT, handler._receive_expired)
            timer.return_value.start.assert_called_once()
            # Invoke the deadline directly; no slow requests or load generation.
            handler._receive_expired()
            handler.connection.shutdown.assert_called_once_with(socket.SHUT_RDWR)
            handler.finish()
            timer.return_value.cancel.assert_called_once()

    def test_failed_auth_does_not_charge_controller(self):
        handler = gateway.Handler.__new__(gateway.Handler)
        handler._same_origin = Mock()
        handler._json = Mock()
        handler.server = Mock()
        handler.server.gateway.token = "test-token"
        from email.message import Message
        fields = Message()
        fields["Authorization"] = "Bearer invalid"
        handler.headers = fields
        handler.do_POST()
        handler.server.allow_request.assert_called_once_with(authenticated=False)
        self.assertEqual(handler._json.call_args.args[0], 401)

    def test_body_deadline_ends_before_dispatch_and_lease_is_forwarded(self):
        from email.message import Message
        for leases, expected in ((["new-lease"], "new-lease"),
                                 ([], None), (["one", "two"], None)):
            with self.subTest(leases=leases):
                handler = gateway.Handler.__new__(gateway.Handler)
                handler._same_origin, handler._json = Mock(), Mock()
                handler.server, handler.receive_timer = Mock(), Mock()
                handler.server.gateway.token = "test-token"
                handler.path = "/api/events"
                handler.rfile = io.BytesIO(b"{}")
                fields = Message()
                for key, value in (("Authorization", "Bearer test-token"),
                                   ("X-Tio-Client", "a" * 64),
                                   ("Content-Type", "application/json"),
                                   ("Content-Length", "2")):
                    fields[key] = value
                for lease in leases:
                    fields["X-Tio-Lease"] = lease
                handler.headers = fields

                def dispatch(*args):
                    handler.receive_timer.cancel.assert_called_once()
                    return {"ok": True}

                handler.server.gateway.perform.side_effect = dispatch
                handler.do_POST()
                handler.server.gateway.perform.assert_called_once_with(
                    "a" * 64, "/api/events", {}, expected)
                self.assertEqual(handler._json.call_args.args[0], 200)


if __name__ == "__main__":
    unittest.main()
