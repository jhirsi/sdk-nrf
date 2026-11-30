-- Copyright (c) 2026 Nordic Semiconductor ASA
--
-- SPDX-License-Identifier: LicenseRef-Nordic-5-Clause
--
-- Wireshark Lua dissector for the DECT NR+ Configuration Data Distribution (CDD)
-- messages carried in CVG Data EP IEs.
--
-- Wireshark's built-in dect_nr dissector hands the CVG payload of an endpoint to the
-- "dect_nr.ep_mux" dissector table, but registers only 0x8002 (IPv6) and 0x8003
-- (6LoWPAN). This script registers the two CDD endpoints:
--
--   0x8004  Configuration Data Request   ETSI TS 103 636-5 V2.2.1, clause C.3.1
--   0x8005  Configuration Data Content   ETSI TS 103 636-5 V2.2.1, clause C.3.2
--
-- The bit fields are decoded with the first field listed in the specification figures in
-- the most significant bits of the octet.
--
-- The CDC data item with EP 0x8003 (IPv6 profile) is decoded as the elements of
-- ETSI TS 103 874-3 V1.2.1, Annex A.1 (IPv6 Control element) and A.2 (IPv6 Address
-- element). The Nordic CDC data item with EP 0xA010 carries the sink Long RD ID.
--
-- Annex A.2 states element lengths of 9 and 18 octets, but its field table gives a 2-octet
-- header, so a prefix element is decoded as 10 octets and an address element as 18 octets.
--
-- The script also decodes the TAP entries 10 to 12 and the segmented SSR downlink data that
-- Wireshark does not reassemble, see the post-dissectors at the end of this file.
--
-- Usage: wireshark -X lua_script:dect_nr_cdd.lua capture.pcap
--   or copy this file to the Wireshark personal Lua plugins folder
--   (Help > About Wireshark > Folders > Personal Lua Plugins).

local ep_names = {
	[0x8002] = "IPv6",
	[0x8003] = "IPv6 profile / 6LoWPAN",
	[0x8004] = "Configuration Data Request",
	[0x8005] = "Configuration Data Content",
	[0xA010] = "Nordic sink Long RD ID",
}

local cdd_pdu_type_vals = {
	[0] = "Complete Configuration Data Content",
}

local service_id_vals = {
	[0x1] = "DNS server",
	[0x2] = "Application server",
	[0x3] = "Device management server",
	[0x4] = "Network time server",
	[0x5] = "DNS-SD proxy address",
}

local cdd_req = Proto("dect_nr_cdd_req", "DECT NR+ CDD Request")
local cdd_rsp = Proto("dect_nr_cdd_rsp", "DECT NR+ CDD Content")

-- Request PDU, TS 103 636-5 clause C.3.1: Type (5 bits), Reserved (3 bits).
local f_req_type = ProtoField.uint8("dect_nr_cdd.req.type", "Type", base.DEC,
				    { [0] = "Request for complete Configuration Data Content" },
				    0xF8)
local f_req_rsvd = ProtoField.uint8("dect_nr_cdd.req.reserved", "Reserved", base.DEC,
				    nil, 0x07)

-- Content PDU, TS 103 636-5 clause C.3.2.
local f_type = ProtoField.uint8("dect_nr_cdd.type", "Type", base.DEC,
				{ [0] = "Full Configuration Data Content PDU" }, 0xF8)
local f_rsvd = ProtoField.uint8("dect_nr_cdd.reserved", "Reserved", base.DEC, nil, 0x07)
local f_sink = ProtoField.uint32("dect_nr_cdd.sink_addr", "Sink address (long RD ID)", base.HEX)
local f_asn = ProtoField.uint8("dect_nr_cdd.asn", "Application sequence number", base.DEC)
local f_items = ProtoField.uint8("dect_nr_cdd.num_items", "Number of CDC data items", base.DEC)
local f_item = ProtoField.bytes("dect_nr_cdd.item", "CDC data item")
local f_item_ep = ProtoField.uint16("dect_nr_cdd.item.ep", "EP address", base.HEX,
				    ep_names)
local f_item_len = ProtoField.uint8("dect_nr_cdd.item.length", "Length", base.DEC)
local f_item_payload = ProtoField.bytes("dect_nr_cdd.item.payload", "Payload")

-- IPv6 profile elements, TS 103 874-3 V1.2.1 Annex A.
local f_prof = ProtoField.bytes("dect_nr_cdd.profile", "IPv6 profile")
local f_ctrl_type = ProtoField.uint8("dect_nr_cdd.profile.element_type", "Element type",
				     base.DEC, { [0] = "IPv6 Control", [1] = "IPv6 Address" },
				     0xC0)
local f_ctrl_version = ProtoField.uint8("dect_nr_cdd.profile.element_version",
				       "Element version", base.DEC, nil, 0x30)
local f_ctrl_rfu = ProtoField.uint8("dect_nr_cdd.profile.control_rfu", "RFU", base.DEC,
				   nil, 0x0E)
local f_ctrl_rereg = ProtoField.bool("dect_nr_cdd.profile.reregister", "Re-register", 8,
				    nil, 0x01)
local f_addr_rfu = ProtoField.uint8("dect_nr_cdd.profile.address_rfu", "RFU", base.DEC,
				   nil, 0x0C)
local f_addr_ptype = ProtoField.uint8("dect_nr_cdd.profile.prefix_type", "Prefix type",
				     base.DEC, { [0] = "64-bit prefix", [1] = "128-bit address" },
				     0x02)
local f_addr_usage = ProtoField.bool("dect_nr_cdd.profile.context_usage", "Context usage", 8,
				    nil, 0x01)
local f_addr_ctx = ProtoField.uint8("dect_nr_cdd.profile.context_id", "Context ID",
				   base.DEC, nil, 0xF0)
local f_addr_service = ProtoField.uint8("dect_nr_cdd.profile.service_id", "Service ID",
				       base.HEX, service_id_vals, 0x0F)
local f_prof_prefix = ProtoField.bytes("dect_nr_cdd.profile.prefix", "Prefix (/64)")
local f_prof_addr = ProtoField.ipv6("dect_nr_cdd.profile.addr", "Address")

-- Nordic sink Long RD ID data item (EP 0xA010).
local f_nordic_sink = ProtoField.uint32("dect_nr_cdd.nordic.sink_long_rd", "Sink long RD ID",
				       base.HEX)

local ex_trunc = ProtoExpert.new("dect_nr_cdd.truncated", "CDD PDU truncated",
			       expert.group.MALFORMED, expert.severity.WARN)
local ex_unknown = ProtoExpert.new("dect_nr_cdd.unknown_ie", "Unknown profile element",
				 expert.group.UNDECODED, expert.severity.NOTE)

cdd_req.fields = { f_req_type, f_req_rsvd }
cdd_rsp.fields = { f_type, f_rsvd, f_sink, f_asn, f_items, f_item, f_item_ep, f_item_len,
		   f_item_payload, f_prof, f_ctrl_type, f_ctrl_version, f_ctrl_rfu, f_ctrl_rereg,
		   f_addr_rfu, f_addr_ptype, f_addr_usage, f_addr_ctx, f_addr_service,
		   f_prof_prefix, f_prof_addr, f_nordic_sink }
cdd_rsp.experts = { ex_trunc, ex_unknown }

local function prefix64_text(tvb_range)
	local parts = {}

	for i = 0, 3 do
		parts[#parts + 1] = string.format("%x", tvb_range(i * 2, 2):uint())
	end

	return table.concat(parts, ":") .. "::/64"
end

-- Decode the IPv6 profile elements of TS 103 874-3 Annex A.
local function dissect_ipv6_profile(tvb, off, plen, tree)
	local stop = off + plen
	local pt = tree:add(f_prof, tvb(off, plen))

	pt:set_text("IPv6 profile (TS 103 874-3 Annex A)")

	while off < stop do
		local hdr = tvb(off, 1):uint()
		local etype = math.floor(hdr / 64)
		local version = math.floor(hdr / 16) % 4

		if version ~= 0 or etype > 1 then
			-- The length of such an element is unknown, so it cannot be skipped.
			pt:add_proto_expert_info(ex_unknown,
				string.format("Unknown element octet 0x%02x", hdr))
			return
		end

		if etype == 0 then
			local st = pt:add(tvb(off, 1), "IPv6 Control element")

			st:add(f_ctrl_type, tvb(off, 1))
			st:add(f_ctrl_version, tvb(off, 1))
			st:add(f_ctrl_rfu, tvb(off, 1))
			st:add(f_ctrl_rereg, tvb(off, 1))
			off = off + 1
		else
			local full = math.floor(hdr / 2) % 2 == 1
			local alen = full and 16 or 8

			if off + 2 + alen > stop then
				pt:add_proto_expert_info(ex_trunc, "IPv6 Address element cut short")
				return
			end
			local st = pt:add(tvb(off, 2 + alen), "IPv6 Address element")

			st:add(f_ctrl_type, tvb(off, 1))
			st:add(f_ctrl_version, tvb(off, 1))
			st:add(f_addr_rfu, tvb(off, 1))
			st:add(f_addr_ptype, tvb(off, 1))
			st:add(f_addr_usage, tvb(off, 1))
			st:add(f_addr_ctx, tvb(off + 1, 1))
			st:add(f_addr_service, tvb(off + 1, 1))
			if full then
				st:add(f_prof_addr, tvb(off + 2, 16))
				st:append_text(": " .. tostring(tvb(off + 2, 16):ipv6()))
			else
				st:add(f_prof_prefix, tvb(off + 2, 8)):set_text(
					"Prefix: " .. prefix64_text(tvb(off + 2, 8)))
				st:append_text(": " .. prefix64_text(tvb(off + 2, 8)))
			end
			off = off + 2 + alen
		end
	end
end

function cdd_req.dissector(tvb, pinfo, tree)
	if tvb:len() < 1 then
		return 0
	end

	local t = tree:add(cdd_req, tvb(0, 1), "DECT NR+ Configuration Data Request")

	t:add(f_req_type, tvb(0, 1))
	t:add(f_req_rsvd, tvb(0, 1))
	pinfo.cols.protocol:append(" CDD")
	pinfo.cols.info:append(" [CDD Request]")

	return tvb:len()
end

function cdd_rsp.dissector(tvb, pinfo, tree)
	local total = tvb:len()

	if total < 7 then
		return 0
	end

	local t = tree:add(cdd_rsp, tvb(0, total), "DECT NR+ Configuration Data Content")

	t:add(f_type, tvb(0, 1))
	t:add(f_rsvd, tvb(0, 1))
	t:add(f_sink, tvb(1, 4))
	t:add(f_asn, tvb(5, 1))
	t:add(f_items, tvb(6, 1))

	local count = tvb(6, 1):uint()
	local off = 7

	for i = 1, count do
		if off + 3 > total then
			t:add_proto_expert_info(ex_trunc, "CDC data item header cut short")
			break
		end

		local ep = tvb(off, 2):uint()
		local len = tvb(off + 2, 1):uint()
		local avail = math.min(len, total - off - 3)
		local it = t:add(f_item, tvb(off, 3 + avail))

		it:set_text(string.format("CDC data item %d: EP 0x%04x (%s), %d bytes", i, ep,
					  ep_names[ep] or "unknown", len))
		it:add(f_item_ep, tvb(off, 2))
		it:add(f_item_len, tvb(off + 2, 1))
		if avail < len then
			it:add_proto_expert_info(ex_trunc, "CDC data item payload cut short")
		end
		if ep == 0x8003 then
			dissect_ipv6_profile(tvb, off + 3, avail, it)
		elseif ep == 0xA010 and avail == 4 then
			it:add(f_nordic_sink, tvb(off + 3, 4))
		elseif avail > 0 then
			it:add(f_item_payload, tvb(off + 3, avail))
		end
		off = off + 3 + avail
	end

	pinfo.cols.protocol:append(" CDD")
	pinfo.cols.info:append(string.format(" [CDD Content: sink 0x%08x, ASN %d]",
					     tvb(1, 4):uint(), tvb(5, 1):uint()))

	return total
end

local ep_table = DissectorTable.get("dect_nr.ep_mux")

if ep_table then
	ep_table:add(0x8004, cdd_req)
	ep_table:add(0x8005, cdd_rsp)
else
	print("dect_nr_cdd.lua: dissector table dect_nr.ep_mux not found; " ..
	      "this Wireshark version has no DECT NR+ dissector")
end

-- Post-dissector for the DECT NR+ TAP entries that older Wireshark builds show as
-- "Unknown TLV". The entries are written by dect_mac_capture.py (layout "tap"):
--
--   10  modem time, bits 63..32 (ticks)
--   11  modem time, bits 31..0 (ticks)
--   12  direction, 1 for a transmitted frame and 0 for a received frame
--
-- The TAP header is 8 octets (version, reserved, TLVs length in octets, length,
-- reserved). Each TLV has a 2-octet type, a 2-octet length, and a value padded to a
-- multiple of 4 octets. All fields are little-endian.
-- Entries Wireshark already decodes are not repeated here.

local MODEM_TICKS_PER_SEC = 69120000

local tap = Proto("dect_tap_ext", "DECT NR+ TAP extension")

local f_tap_tx = ProtoField.bool("dect_tap_ext.tx", "Transmitted by capturing device")
local f_tap_dir = ProtoField.string("dect_tap_ext.dir", "Direction")
local f_tap_ticks = ProtoField.uint64("dect_tap_ext.modem_ticks", "Modem time (ticks)")
local f_tap_time = ProtoField.double("dect_tap_ext.modem_time", "Modem time (s)")

tap.fields = { f_tap_tx, f_tap_dir, f_tap_ticks, f_tap_time }

local f_protocols = Field.new("frame.protocols")

function tap.dissector(tvb, pinfo, tree)
	local protocols = f_protocols()

	if not protocols or not string.find(tostring(protocols.value), "dect_nr_tap", 1, true) or
	   tvb:len() < 8 then
		return
	end

	local tlvs_len = tvb(2, 2):le_uint()
	local off = 8
	local end_off = math.min(8 + tlvs_len, tvb:len())
	local hi, lo, tx

	while off + 4 <= end_off do
		local etype = tvb(off, 2):le_uint()
		local elen = tvb(off + 2, 2):le_uint()

		if off + 4 + elen > end_off then
			break
		end
		if etype == 10 and elen == 4 then
			hi = tvb(off + 4, 4):le_uint()
		elseif etype == 11 and elen == 4 then
			lo = tvb(off + 4, 4):le_uint()
		elseif etype == 12 and elen == 2 then
			tx = tvb(off + 4, 2):le_uint()
		end
		off = off + 4 + math.floor((elen + 3) / 4) * 4
	end

	if hi == nil and lo == nil and tx == nil then
		return
	end

	local item = tree:add(tap, tvb(0, math.min(end_off, tvb:len())))

	if tx ~= nil then
		item:add(f_tap_tx, tx ~= 0):set_generated()
		item:add(f_tap_dir, tx ~= 0 and "TX" or "RX"):set_generated()
	end
	if hi ~= nil and lo ~= nil then
		local ticks = hi * 4294967296 + lo

		item:add(f_tap_ticks, UInt64(lo, hi)):set_generated()
		item:add(f_tap_time, ticks / MODEM_TICKS_PER_SEC):set_generated()
	end
end

register_postdissector(tap)

-- Post-dissector for the Nordic Sink Source Routing (SSR) downlink frames.
--
-- The sink sends downlink data, for example a ping reply, as a DLC PDU of IE type 6 (service
-- type 1 followed by DLC extension headers), segmented over several MAC PDUs. Wireshark does
-- not reassemble these segments and decodes the payload bytes of the last segment as DLC
-- extension headers. This script reassembles the segments itself and decodes the chain that
-- the sink writes (dect_phy_mac_ssr.c):
--
--   Next Hop extension  (type 2, fixed length)  one per remaining hop
--   Route extension     (type 0, 8-bit length)  routing header, TS 103 636-5 Table 5.3.4-1
--   CVG extension       (type 1, no length)     the CVG PDU that fills the rest of the SDU
--
-- The CVG PDU is handed to the "dect_nr.ep_mux" table, so that Wireshark decodes the 6LoWPAN,
-- IPv6 and ICMPv6 layers. The Info column of the last segment then shows, for example, the
-- Echo (ping) reply, and the filter "icmpv6.type == 129" finds it.

local ssr_route_type_vals = {
	[0] = "Uplink to backend",
	[3] = "Downlink from backend",
	[4] = "Source routed downlink",
	[5] = "RD to RD",
}

local ssr_si_vals = {
	[0] = "complete SDU",
	[1] = "first segment",
	[2] = "last segment",
	[3] = "middle segment",
}

local ssr = Proto("dect_ssr", "DECT NR+ SSR downlink (reassembled)")

local f_ssr_sn = ProtoField.uint16("dect_ssr.sn", "DLC sequence number", base.DEC)
local f_ssr_si = ProtoField.uint8("dect_ssr.si", "Segmentation indication", base.DEC,
			       ssr_si_vals)
local f_ssr_frames = ProtoField.string("dect_ssr.frames", "Segment frames")
local f_ssr_len = ProtoField.uint32("dect_ssr.reassembled_len", "Reassembled DLC SDU length",
				  base.DEC)
local f_ssr_next = ProtoField.uint32("dect_ssr.next_hop", "Next hop address", base.HEX)
local f_ssr_rtype = ProtoField.uint8("dect_ssr.route.type", "Routing type", base.DEC,
				   ssr_route_type_vals, 0x07)
local f_ssr_rsrc = ProtoField.uint32("dect_ssr.route.src", "Source address", base.HEX)
local f_ssr_rdst = ProtoField.uint32("dect_ssr.route.dst", "Destination address", base.HEX)
local f_ssr_ep = ProtoField.uint16("dect_ssr.cvg.endpoint", "CVG endpoint mux", base.HEX,
			       ep_names)
local f_ssr_cvg_sn = ProtoField.uint16("dect_ssr.cvg.sn", "CVG sequence number", base.DEC,
				   nil, 0x0FFF)

ssr.fields = { f_ssr_sn, f_ssr_si, f_ssr_frames, f_ssr_len, f_ssr_next, f_ssr_rtype,
	       f_ssr_rsrc, f_ssr_rdst, f_ssr_ep, f_ssr_cvg_sn }

local ex_ssr_part = ProtoExpert.new("dect_ssr.incomplete", "DLC SDU is not complete yet",
				  expert.group.REASSEMBLE, expert.severity.COMMENT)
local ex_ssr_bad = ProtoExpert.new("dect_ssr.malformed", "SSR DLC SDU cannot be decoded",
			       expert.group.MALFORMED, expert.severity.WARN)

ssr.experts = { ex_ssr_part, ex_ssr_bad }

local f_mac_sdu = Field.new("dect_nr.mac.mux_hdr.mac_sdu")

-- Segments waiting for the rest of their SDU, by DLC sequence number, and the result of each
-- SDU that was handled, by frame number and SDU index. The second table lets Wireshark
-- dissect a frame again without adding its segment twice.
local ssr_pending = {}
local ssr_done = {}

local function ssr_collect(pinfo, index, sdu)
	local key = pinfo.number .. ":" .. index

	if ssr_done[key] then
		return ssr_done[key]
	end
	local b0 = sdu:get_index(0)
	local b1 = sdu:get_index(1)
	local si = math.floor(b0 / 4) % 4
	local sn = (b0 % 4) * 256 + b1
	local res = { sn = sn, si = si }
	local hdr = 2

	if si == 2 or si == 3 then
		if sdu:len() < 4 then
			res.error = "Segmentation offset cut short"
			ssr_done[key] = res
			return res
		end
		res.offset = sdu:get_index(2) * 256 + sdu:get_index(3)
		hdr = 4
	end
	local body = sdu:subset(hdr, sdu:len() - hdr)

	if si == 0 then
		res.data = body
		res.frames = { pinfo.number }
	elseif si == 1 then
		local p = { data = ByteArray.new(), frames = { pinfo.number } }

		p.data:append(body)
		ssr_pending[sn] = p
	else
		local p = ssr_pending[sn]

		if not p or p.data:len() ~= res.offset then
			res.error = "Earlier segments of this SDU are not in the capture"
		else
			p.data:append(body)
			p.frames[#p.frames + 1] = pinfo.number
			if si == 2 then
				res.data = p.data
				res.frames = p.frames
				ssr_pending[sn] = nil
			end
		end
	end
	ssr_done[key] = res

	return res
end

local function ssr_id_text(id)
	if id == 0xFFFFFFFE then
		return "backend"
	elseif id == 0xFFFFFFFF then
		return "broadcast"
	end
	return string.format("0x%08x", id)
end

-- Decode the routing header of TS 103 636-5 Table 5.3.4-1 and return its length, or nil.
local function ssr_route(full, pos, avail, tree)
	if avail < 2 then
		return nil
	end
	local b0 = full(pos, 1):uint()
	local b1 = full(pos + 1, 1):uint()
	local hops = math.floor(b1 / 64)
	local dest_add = math.floor(b1 / 8) % 8
	local rtype = b1 % 8
	local src = dest_add == 0 or dest_add == 1 or dest_add == 2
	local dst = dest_add == 0 or dest_add == 3
	local len = 2 + (src and 4 or 0) + (dst and 4 or 0) + (hops > 0 and 1 or 0) +
		    (hops > 1 and 1 or 0) + (b0 % 2 == 1 and 4 or 0) + (rtype == 5 and 1 or 0)

	if len > avail then
		return nil
	end
	local rt = tree:add(full(pos, len), "Routing header")
	local ptr = pos + 2

	rt:add(f_ssr_rtype, full(pos + 1, 1))
	if src then
		rt:add(f_ssr_rsrc, full(ptr, 4))
		ptr = ptr + 4
	end
	if dst then
		rt:add(f_ssr_rdst, full(ptr, 4))
	end
	rt:append_text(string.format(": %s",
		ssr_route_type_vals[rtype] or ("type " .. rtype)))

	return len
end

-- The CVG Data EP IE of TS 103 636-5 clause 6, with the endpoint and the sequence number.
local function ssr_cvg(full, pos, tree, pinfo)
	local avail = full:len() - pos

	if avail < 5 then
		return false
	end
	local b0 = full(pos, 1):uint()
	local ext = math.floor(b0 / 64)
	local ietype = b0 % 32
	local off = pos + 1 + (ext == 1 and 1 or ext == 2 and 2 or 0)

	if ietype ~= 2 or ext == 3 or off + 4 > full:len() then
		return false
	end
	local ep = full(off, 2):uint()
	local flags = full(off + 2, 1):uint()
	local si = math.floor(flags / 64)
	local sli = math.floor(flags / 32) % 2
	local data = off + 4 + (sli == 1 and 2 or 0)

	local ct = tree:add(full(pos, data - pos), "CVG Data EP IE")

	ct:add(f_ssr_ep, full(off, 2))
	ct:add(f_ssr_cvg_sn, full(off + 2, 2))
	if si ~= 0 or data > full:len() then
		return false
	end

	local ep_table = DissectorTable.get("dect_nr.ep_mux")
	local payload = full(data, full:len() - data):tvb()

	return ep_table and ep_table:try(ep, payload, pinfo, tree) ~= 0
end

local function ssr_decode(full, pinfo, item, tree, res)
	local pos = 0
	local n = full:len()
	local dest

	while pos < n do
		local tag = full(pos, 1):uint()
		local ext = math.floor(tag / 64)
		local etype = tag % 64
		local size

		if ext == 3 or etype > 4 then
			item:add_proto_expert_info(ex_ssr_bad,
				string.format("Unknown extension octet 0x%02x", tag))
			return
		end
		if etype == 1 then
			-- The CVG extension has no length and fills the rest of the SDU.
			if not ssr_cvg(full, pos + 1, item, pinfo) then
				item:add_proto_expert_info(ex_ssr_bad, "CVG PDU cannot be decoded")
			end
			return dest
		end
		local start = pos
		pos = pos + 1
		if ext == 1 and pos < n then
			size = full(pos, 1):uint()
		elseif ext == 2 and pos + 1 < n then
			size = full(pos, 2):uint()
		end
		pos = pos + ext
		if etype == 2 then
			if pos + 4 > n then
				item:add_proto_expert_info(ex_ssr_bad, "Next Hop extension cut short")
				return
			end
			local nh = item:add(full(start, pos + 4 - start), "Next Hop extension")

			nh:add(f_ssr_next, full(pos, 4))
			pos = pos + 4
		elseif etype == 0 then
			local len = ssr_route(full, pos, n - pos, item)

			if not len or (size and size ~= len) then
				item:add_proto_expert_info(ex_ssr_bad, "Route extension cannot be decoded")
				return
			end
			if (full(pos + 1, 1):uint() % 8) ~= 5 then
				local b1 = full(pos + 1, 1):uint()
				local dest_add = math.floor(b1 / 8) % 8

				if dest_add == 0 or dest_add == 3 then
					dest = full(pos + 2 + (dest_add == 0 and 4 or 0), 4):uint()
				end
			end
			pos = pos + len
		else
			-- Register and Error extensions fill the rest of the SDU.
			item:add(full(start, n - start), "Control extension, type " .. etype)
			return dest
		end
	end

	return dest
end

function ssr.dissector(tvb, pinfo, tree)
	local sdus = { f_mac_sdu() }

	for index, fi in ipairs(sdus) do
		local sdu = fi.value

		if sdu and sdu:len() >= 2 and math.floor(sdu:get_index(0) / 16) == 6 then
			local res = ssr_collect(pinfo, index, sdu)
			local range = fi.range or tvb(0, 0)
			local item = tree:add(ssr, range)
			local before = tostring(pinfo.cols.info)

			item:add(f_ssr_sn, res.sn):set_generated()
			item:add(f_ssr_si, res.si):set_generated()
			if res.error then
				item:add_proto_expert_info(ex_ssr_bad, res.error)
				pinfo.cols.info = string.format("[SSR DLC SN %d: %s] | %s", res.sn,
								res.error, before)
			elseif not res.data then
				item:add_proto_expert_info(ex_ssr_part)
				pinfo.cols.info = string.format(
					"[SSR DLC SN %d, %s, continues in a later frame] | %s",
					res.sn, ssr_si_vals[res.si], before)
			else
				local full = res.data:tvb("Reassembled DLC SDU")
				local frames = {}

				for _, f in ipairs(res.frames) do
					frames[#frames + 1] = tostring(f)
				end
				item:add(f_ssr_frames, table.concat(frames, ", ")):set_generated()
				item:add(f_ssr_len, full:len()):set_generated()
				item:set_text(string.format(
					"DECT NR+ SSR downlink, DLC SN %d, %d bytes from frame(s) %s",
					res.sn, full:len(), table.concat(frames, ", ")))

				local dest = ssr_decode(full, pinfo, item, tree, res)
				local after = tostring(pinfo.cols.info)
				local inner = ""

				if after ~= before then
					inner = string.sub(after, 1, #before) == before and
						string.sub(after, #before + 1) or after
					inner = string.gsub(inner, "^%s+", "") .. " "
				end
				pinfo.cols.info = string.format("%s[SSR%s, DLC SN %d, %d bytes] | %s",
					inner, dest and (" to " .. ssr_id_text(dest)) or "",
					res.sn, full:len(), before)
			end
		end
	end
end

register_postdissector(ssr)
