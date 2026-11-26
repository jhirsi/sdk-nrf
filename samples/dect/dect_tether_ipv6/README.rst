.. _dect_tether_ipv6_sample:

.. ncs-sample::
   :title: nRF91x1: DECT NR+ IPv6 tethering

   The DECT NR+ IPv6 tethering sample shows how to expose a DECT NR+ uplink to a wired Ethernet host without SLAAC, using IPv6 Router Advertisements and a minimal DHCPv6 server.
   It uses the :ref:`lib_dect_tethering` library.
   The default build uses modem-side DECT MAC (:kconfig:option:`CONFIG_DECT_MDM`).
   An optional application-core MAC gateway (mesh leaf, CVG/CDD, HARQ) is described in
   :ref:`dect_tether_ipv6_description`.

   .. note::
      The current implementation is :ref:`experimental <software_maturity>`.

   See the subpages for detailed documentation on the sample and OS-specific usage.

.. _dect_tether_ipv6_subpages:

.. toctree::
   :maxdepth: 1
   :caption: Subpages:

   doc/description
   doc/windows
   doc/ubuntu
