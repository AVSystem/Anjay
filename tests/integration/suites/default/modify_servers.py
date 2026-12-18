# -*- coding: utf-8 -*-
#
# Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
# AVSystem Anjay LwM2M SDK
# All rights reserved.
#
# Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
# See the attached LICENSE file for details.

import socket

from framework.lwm2m_test import *


class ManagementWriteSurvivesAbruptRestart(test_suite.Lwm2mSingleServerTest,
                                          test_suite.Lwm2mDmOperations):
    def _start_demo(self, cmdline_args, *args, **kwargs):
        self._last_start_demo_args = list(cmdline_args)
        return super()._start_demo(cmdline_args, *args, **kwargs)

    def setUp(self):
        self._persistence_dir = self.make_persistence_dir()
        super().setUp(lifetime=300,
                      extra_cmdline_args=['--persistence-dir', self._persistence_dir])

    def runTest(self):
        # Establish that the initial configuration has reached persistence.
        _, persisted = self.read_log_until_match(
            b'Anjay state persisted, generation: [0-9]+, location: [AB]',
            timeout_s=5, alt_offset=0)
        self.assertIsNotNone(persisted)
        self.assertEqual(self.read_resource(self.serv, OID.Server, 1,
                                           RID.Server.Lifetime).content,
                         b'300')

        # write_resource waits for 2.04 Changed. Kill immediately afterward,
        # without waiting for another persistence log or graceful shutdown.
        # This should work because 2.04 is sent to the server after actually
        # persisting the state.
        self.write_resource(self.serv, OID.Server, 1, RID.Server.Lifetime,
                            content=b'900')
        self._terminate_demo(force_kill=True)
        self.demo_process = None

        self.assertTrue(any(self.read_persistence_snapshots(self._persistence_dir).values()))
        self.serv.reset()
        self._start_demo(self._last_start_demo_args)

        # The command line still specifies 300. Both registration and Read must
        # use 900, proving that the acknowledged management Write was persisted.
        self.assertDemoRegisters(lifetime=900)
        self.assertEqual(self.read_resource(self.serv, OID.Server, 1,
                                           RID.Server.Lifetime).content,
                         b'900')


class ModifyServersTest(test_suite.Lwm2mTest):
    def setUp(self):
        self.setup_demo_with_servers(servers=2, auto_register=False)

    def tearDown(self):
        self.coap_ping(self.servers[0])
        self.coap_ping(self.servers[1])
        self.request_demo_shutdown()
        self.assertDemoDeregisters(self.servers[0], path='/rd/demo')
        self.assertDemoDeregisters(self.servers[1], path='/rd/server3')
        self.teardown_demo_with_servers(auto_deregister=False)

    def runTest(self):
        self.assertDemoRegisters(server=self.servers[0], location='/rd/demo')
        self.assertDemoRegisters(server=self.servers[1], location='/rd/server2')

        # remove second server
        self.communicate("trim-servers 1")
        self.assertDemoDeregisters(server=self.servers[1], path='/rd/server2')
        self.assertDemoUpdatesRegistration(server=self.servers[0], content=ANY)

        # add another server
        self.communicate("add-server coap://127.0.0.1:%d" % self.servers[1].get_listen_port())
        self.assertDemoUpdatesRegistration(server=self.servers[0], content=ANY)
        self.assertDemoRegisters(server=self.servers[1], location='/rd/server3')
