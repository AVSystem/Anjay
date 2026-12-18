# -*- coding: utf-8 -*-
#
# Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
# AVSystem Anjay LwM2M SDK
# All rights reserved.
#
# Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
# See the attached LICENSE file for details.

import os

from framework.lwm2m_test import *
from suites.default.bootstrap_client import BootstrapTest


class BootstrapTransactionTest(test_suite.Lwm2mTest):
    def setUp(self):
        self.setup_demo_with_servers(servers=1, num_servers_passed=0, bootstrap_server=True,
                                     extra_cmdline_args=['--bootstrap-timeout', '-1'])

    def tearDown(self):
        self.teardown_demo_with_servers(auto_deregister=False)

    def runTest(self):
        self.assertDemoRequestsBootstrap()

        # Create Server object
        req = Lwm2mWrite('/%d/1' % (OID.Server,),
                         TLV.make_resource(RID.Server.Lifetime, 60).serialize() + TLV.make_resource(
                             RID.Server.ShortServerID, 1).serialize() + TLV.make_resource(
                             RID.Server.NotificationStoring, True).serialize() + TLV.make_resource(
                             RID.Server.Binding, "U").serialize(),
                         format=coap.ContentFormat.APPLICATION_LWM2M_TLV)
        self.bootstrap_server.send(req)
        self.assertMsgEqual(Lwm2mChanged.matching(req)(), self.bootstrap_server.recv())

        # Create Security object
        regular_serv_uri = 'coap://127.0.0.1:%d' % self.servers[0].get_listen_port()

        req = Lwm2mWrite('/%d/2' % (OID.Security,), TLV.make_resource(RID.Security.ServerURI,
                                                                      regular_serv_uri).serialize() + TLV.make_resource(
            RID.Security.Bootstrap, 0).serialize() + TLV.make_resource(RID.Security.Mode,
                                                                       3).serialize() + TLV.make_resource(
            RID.Security.ShortServerID, 1).serialize() + TLV.make_resource(
            RID.Security.PKOrIdentity, "").serialize() + TLV.make_resource(RID.Security.SecretKey,
                                                                           "").serialize(),
                         format=coap.ContentFormat.APPLICATION_LWM2M_TLV)
        self.bootstrap_server.send(req)
        self.assertMsgEqual(Lwm2mChanged.matching(req)(), self.bootstrap_server.recv())

        # create incomplete Geo-Points object
        req = Lwm2mWrite('/%d/42' % (OID.GeoPoints,),
                         TLV.make_resource(RID.GeoPoints.Latitude, 42.0).serialize(),
                         format=coap.ContentFormat.APPLICATION_LWM2M_TLV)
        self.bootstrap_server.send(req)
        self.assertMsgEqual(Lwm2mChanged.matching(req)(), self.bootstrap_server.recv())

        # send Bootstrap Finish
        req = Lwm2mBootstrapFinish()
        self.bootstrap_server.send(req)
        self.assertMsgEqual(Lwm2mErrorResponse.matching(req)(coap.Code.RES_NOT_ACCEPTABLE),
                            self.bootstrap_server.recv())

        # still bootstrapping, so nothing shall be sent to the regular server
        with self.assertRaises(socket.timeout):
            print(self.servers[0].recv(timeout_s=5))

        # check that still bootstrapping indeed
        req = Lwm2mWrite('/%d/42' % (OID.GeoPoints,),
                         TLV.make_resource(RID.GeoPoints.Longitude, 69.0).serialize(),
                         format=coap.ContentFormat.APPLICATION_LWM2M_TLV)
        self.bootstrap_server.send(req)
        self.assertMsgEqual(Lwm2mChanged.matching(req)(), self.bootstrap_server.recv())


class InterruptedBootstrapRestoresPreviousConfiguration(BootstrapTest.Test):
    def _start_demo(self, cmdline_args, *args, **kwargs):
        self._last_start_demo_args = list(cmdline_args)
        return super()._start_demo(cmdline_args, *args, **kwargs)

    def setUp(self):
        self._persistence_dir = self.make_persistence_dir()
        super().setUp(num_servers_passed=0, timeout_s=-1,
                      extra_cmdline_args=['--persistence-dir', self._persistence_dir])

    def runTest(self):
        # Commit a configuration learned through Bootstrap, so the command line
        # cannot recreate the management account if persistence fails to restore.
        self.assertDemoRequestsBootstrap()
        self.add_server(server_iid=1, security_iid=2, lifetime=300,
                        server_uri='coap://127.0.0.1:%d'
                                   % self.serv.get_listen_port())
        self.seek_demo_log_to_end()
        self.perform_bootstrap_finish()
        self.assertIsNotNone(self.read_log_until_match(
            b'Anjay state persisted, generation: [0-9]+, location: [AB]',
            timeout_s=5))
        self.assertDemoRegisters(lifetime=300)
        committed_snapshots = self.read_persistence_snapshots(self._persistence_dir)
        self.assertTrue(any(committed_snapshots.values()))

        # Start another Bootstrap transaction and modify both persisted objects.
        # Each Write is acknowledged, but Bootstrap Finish is deliberately absent.
        self.execute_resource(self.serv, OID.Server, 1,
                              RID.Server.RequestBootstrapTrigger)
        self.assertDemoRequestsBootstrap()
        self.write_resource(self.bootstrap_server, OID.Server, 1,
                            RID.Server.Lifetime, content=b'900')
        self.write_resource(self.bootstrap_server, OID.Security, 2,
                            RID.Security.ServerURI,
                            content=b'coap://127.0.0.1:1')

        # SIGKILL bypasses transaction rollback and graceful-shutdown persistence.
        self._terminate_demo(force_kill=True)
        self.demo_process = None
        self.assertEqual(self.read_persistence_snapshots(self._persistence_dir),
                         committed_snapshots)

        self.serv.reset()
        self.bootstrap_server.reset()
        self._start_demo(self._last_start_demo_args)

        # Reaching the original management socket verifies the restored Security
        # URI. Registration and Read verify that Server Lifetime is still 300.
        self.assertDemoRegisters(lifetime=300)
        self.assertEqual(self.read_resource(self.serv, OID.Server, 1,
                                           RID.Server.Lifetime).content,
                         b'300')


class SetLifetimeThroughApiDuringBootstrapIsRejected(BootstrapTest.Test):
    def setUp(self):
        super().setUp(num_servers_passed=0, timeout_s=-1)

    def runTest(self):
        self.assertDemoRequestsBootstrap()
        self.add_server(server_iid=1,
                        security_iid=2,
                        server_uri='coap://127.0.0.1:%d' % self.serv.get_listen_port(),
                        lifetime=60)

        # The Server Object joined the Bootstrap transaction while empty, so
        # saved_instances is NULL even though the transaction is active.
        self.assertIsNotNone(self.communicate(
            'set-lifetime 1 120',
            match_regex='Could not set server lifetime to the desired value'))

        self.perform_bootstrap_finish()
        self.assertDemoRegisters(self.serv, lifetime=60)


class BootstrapTransactionPersistenceTest(test_suite.Lwm2mTest, test_suite.Lwm2mDmOperations):
    def _start_demo(self, cmdline_args, **kwargs):
        self._last_start_demo_args = cmdline_args
        return super()._start_demo(cmdline_args, **kwargs)

    def setUp(self):
        self._persistence_dir = self.make_persistence_dir()
        self.setup_demo_with_servers(servers=0, bootstrap_server=True,
                                     extra_cmdline_args=['--bootstrap-timeout', '-1',
                                                         '--persistence-dir',
                                                         self._persistence_dir])

    def tearDown(self):
        self.teardown_demo_with_servers(auto_deregister=False)

    def runTest(self):
        self.assertDemoRequestsBootstrap()
        initial_snapshots = self.read_persistence_snapshots(self._persistence_dir)
        self.assertTrue(any(initial_snapshots.values()), 'No initial DM persistence snapshot')

        # Create Server object without Binding
        req = Lwm2mWrite('/%d/1' % (OID.Server,),
                         TLV.make_resource(RID.Server.Lifetime, 60).serialize() + TLV.make_resource(
                             RID.Server.ShortServerID, 1).serialize() + TLV.make_resource(
                             RID.Server.NotificationStoring, True).serialize(),
                         format=coap.ContentFormat.APPLICATION_LWM2M_TLV)
        self.bootstrap_server.send(req)
        self.assertMsgEqual(Lwm2mChanged.matching(req)(), self.bootstrap_server.recv())

        # Create Security object without URI
        req = Lwm2mWrite('/%d/2' % (OID.Security,), TLV.make_resource(RID.Security.Bootstrap,
                                                                      0).serialize() + TLV.make_resource(
            RID.Security.Mode, 3).serialize() + TLV.make_resource(RID.Security.ShortServerID,
                                                                  1).serialize() + TLV.make_resource(
            RID.Security.PKOrIdentity, "").serialize() + TLV.make_resource(RID.Security.SecretKey,
                                                                           "").serialize(),
                         format=coap.ContentFormat.APPLICATION_LWM2M_TLV)
        self.bootstrap_server.send(req)
        self.assertMsgEqual(Lwm2mChanged.matching(req)(), self.bootstrap_server.recv())

        # send Bootstrap Finish
        req = Lwm2mBootstrapFinish()
        self.bootstrap_server.send(req)
        self.assertMsgEqual(Lwm2mErrorResponse.matching(req)(coap.Code.RES_NOT_ACCEPTABLE),
                            self.bootstrap_server.recv())

        self.request_demo_shutdown()
        self._terminate_demo()
        self.assertTrue(self.read_persistence_snapshots(self._persistence_dir)
                        == initial_snapshots,
                        'Failed Bootstrap Finish changed the persisted state')

        self.bootstrap_server.reset()
        restart_log_offset = os.path.getsize(self.demo_process.log_file_path)
        self._start_demo(self._last_start_demo_args)
        _, restored = self.read_log_until_match(b'Anjay state restored from persistence',
                                                timeout_s=1, alt_offset=restart_log_offset)
        self.assertIsNotNone(restored)

        # Demo shall launch, with the initial server configuration
        self.assertDemoRequestsBootstrap()

        # The previously created instances shall not be present
        discover_result = self.discover(self.bootstrap_server).content.decode()
        self.assertNotIn('</%d/1' % (OID.Server,), discover_result)
        self.assertNotIn('</%d/2' % (OID.Security,), discover_result)


class UnregisteringAndRegisteringObjectsDuringBootstrapTransaction(BootstrapTest.Test):
    def setUp(self):
        super().setUp(num_servers_passed=1)

    def tearDown(self):
        super().tearDown(auto_deregister=False)

    def runTest(self):
        self.execute_resource(self.serv, OID.Server, 2, RID.Server.RequestBootstrapTrigger)

        self.assertDemoRequestsBootstrap()
        self.write_instance(self.bootstrap_server, oid=OID.Test, iid=42, content=b'')
        self.communicate('unregister-object %d' % OID.Test, timeout=5)
        self.communicate('reregister-object %d' % OID.Test, timeout=5)


class NotificationDuringBootstrap(BootstrapTest.Test, test_suite.Lwm2mDtlsSingleServerTest):
    def setUp(self):
        super().setUp(num_servers_passed=1)

    def runTest(self):
        self.observe(self.serv, OID.Device, 0, RID.Device.CurrentTime)

        self.execute_resource(self.serv, OID.Server, 2, RID.Server.RequestBootstrapTrigger)
        self.assertDemoRequestsBootstrap()
        start_time = time.time()

        notifications = 0
        # Notifications generated before Request Bootstrap might still be sent
        deadline = time.time() + 1
        while True:
            try:
                self.assertIsInstance(self.serv.recv(deadline=deadline), Lwm2mNotify)
                notifications += 1
            except socket.timeout:
                break

        deadline += 4
        with self.assertRaises(socket.timeout):
            print(self.serv.recv(deadline=deadline))

        self.serv.reset()

        self.perform_bootstrap_finish()

        # demo will resume DTLS session without sending any LwM2M messages
        self.serv.listen()

        notifications = 0
        while True:
            try:
                self.assertIsInstance(self.serv.recv(timeout_s=0.8), Lwm2mNotify)
                notifications += 1
            except socket.timeout:
                end_time = time.time()
                break

        self.assertTrue(
            round(end_time - start_time - 2) <= notifications <= round(end_time - start_time + 2))


class NotificationDuringBootstrapInQueueMode(BootstrapTest.Test,
                                             test_suite.Lwm2mDtlsSingleServerTest):
    def setUp(self):
        super().setUp(num_servers_passed=1, extra_cmdline_args=['--binding=UQ'],
                      auto_register=False)
        # demo will perform all DTLS handshakes before sending Register
        self.serv.listen()
        self.bootstrap_server.listen()
        self.assertDemoRegisters(binding='UQ')

    def runTest(self):
        self.observe(self.serv, OID.Device, 0, RID.Device.CurrentTime)

        self.execute_resource(self.serv, OID.Server, 2, RID.Server.RequestBootstrapTrigger)
        self.assertDemoRequestsBootstrap()
        start_time = time.time()

        notifications = 0
        # Notifications generated before Request Bootstrap might still be sent
        deadline = time.time() + 1
        while True:
            try:
                self.assertIsInstance(self.serv.recv(deadline=deadline), Lwm2mNotify)
                notifications += 1
            except socket.timeout:
                break

        deadline += 4
        with self.assertRaises(socket.timeout):
            print(self.serv.recv(deadline=deadline))

        self.serv.reset()

        self.perform_bootstrap_finish()

        # demo will resume DTLS session without sending any LwM2M messages
        self.serv.listen()

        while True:
            try:
                self.assertIsInstance(self.serv.recv(timeout_s=0.8), Lwm2mNotify)
                notifications += 1
            except socket.timeout:
                end_time = time.time()
                break

        self.assertTrue(
            round(end_time - start_time - 2) <= notifications <= round(end_time - start_time + 2))


class DisableServerDuringBootstrap(BootstrapTest.Test):
    def setUp(self):
        super().setUp(num_servers_passed=1)

    def tearDown(self):
        super().tearDown(auto_deregister=False)

    def runTest(self):
        self.execute_resource(self.serv, OID.Server, 2, RID.Server.RequestBootstrapTrigger)
        self.serv.reset()
        self.assertDemoRequestsBootstrap()

        self.communicate('disable-server 2 3', timeout=5)

        with self.assertRaises(socket.timeout):
            print(self.serv.recv(timeout_s=5))


class EnableServerDuringBootstrap(BootstrapTest.Test):
    def setUp(self):
        super().setUp(num_servers_passed=1)

    def tearDown(self):
        super().tearDown(auto_deregister=False)

    def runTest(self):
        self.execute_resource(self.serv, OID.Server, 2, RID.Server.RequestBootstrapTrigger)
        self.serv.reset()
        self.assertDemoRequestsBootstrap()

        self.communicate('disable-server 2 -1', timeout=5)
        self.communicate('enable-server 2', timeout=5)

        with self.assertRaises(socket.timeout):
            print(self.serv.recv(timeout_s=5))


class ExitOfflineDuringBootstrap(BootstrapTest.Test):
    def setUp(self):
        super().setUp(num_servers_passed=1)

    def tearDown(self):
        super().tearDown(auto_deregister=False)

    def runTest(self):
        self.execute_resource(self.serv, OID.Server, 2, RID.Server.RequestBootstrapTrigger)
        self.serv.reset()
        self.assertDemoRequestsBootstrap()

        self.communicate('exit-offline', timeout=5)

        with self.assertRaises(socket.timeout):
            print(self.serv.recv(timeout_s=5))


class EnterAndExitOfflineDuringBootstrap(BootstrapTest.Test):
    def setUp(self):
        super().setUp(num_servers_passed=1)

    def tearDown(self):
        super().tearDown(auto_deregister=False)

    def runTest(self):
        self.execute_resource(self.serv, OID.Server, 2, RID.Server.RequestBootstrapTrigger)
        self.serv.reset()
        self.assertDemoRequestsBootstrap()

        self.communicate('enter-offline', timeout=5)
        with self.assertRaises(socket.timeout):
            print(self.serv.recv(timeout_s=2))
        self.communicate('exit-offline', timeout=5)

        self.assertDemoRequestsBootstrap()

        with self.assertRaises(socket.timeout):
            print(self.serv.recv(timeout_s=5))


class ReconnectDuringBootstrap(BootstrapTest.Test):
    def setUp(self):
        super().setUp(num_servers_passed=1)

    def tearDown(self):
        super().tearDown(auto_deregister=False)

    def runTest(self):
        self.execute_resource(self.serv, OID.Server, 2, RID.Server.RequestBootstrapTrigger)
        self.serv.reset()
        self.assertDemoRequestsBootstrap()

        self.communicate('reconnect', timeout=5)
        self.assertDemoRequestsBootstrap()

        with self.assertRaises(socket.timeout):
            print(self.serv.recv(timeout_s=5))
