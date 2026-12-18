..
   Copyright 2017-2026 AVSystem <avsystem@avsystem.com>
   AVSystem Anjay LwM2M SDK
   All rights reserved.

   Licensed under AVSystem Anjay LwM2M Client SDK - Non-Commercial License.
   See the attached LICENSE file for details.

Migrating from older versions
=============================

.. note::

    Each of these documents is intended to be stand-alone and complete guide for
    migrating from the specified version to the newest one.

    In other words, if you are migrating from e.g. Anjay 2.4, you **only** need
    to follow :doc:`Migrating/MigratingFromAnjay24`. All the relevant
    information from :doc:`Migrating/MigratingFromAnjay26` etc. is included
    there as well.

Applications that keep credentials in an HSM and are switching to managed
slots and partitions should also read
:ref:`Migrating an application with HSM credentials <cf-hsm-legacy-migration>`.
It covers restoring older persistence data while keeping existing HSM
references valid.

.. toctree::
   :glob:
   :titlesonly:

   Migrating/MigratingFromAnjay225
   Migrating/MigratingCustomEntropy
   Migrating/MigratingFromAnjay24
   Migrating/MigratingFromAnjay26
   Migrating/MigratingFromAnjay27
   Migrating/MigratingFromAnjay28
   Migrating/MigratingFromAnjay214
   Migrating/MigratingFromAnjay215
   Migrating/MigratingFromAnjay30
   Migrating/MigratingFromAnjay32
   Migrating/MigratingFromAnjay33
   Migrating/MigratingFromAnjay34
   Migrating/MigratingFromAnjay37
   Migrating/MigratingFromAnjay310
   Migrating/MigratingFromAnjay312
   Migrating/MigratingFromAnjay313
   Migrating/MigratingFromAnjay314
   Migrating/MigratingFromAnjay315
   Migrating/MigratingHsmPersistence
