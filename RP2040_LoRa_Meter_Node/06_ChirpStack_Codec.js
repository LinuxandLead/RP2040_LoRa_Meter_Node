function bytesToFloat32BE(b, offset) {
  var buf = new ArrayBuffer(4);
  var view = new DataView(buf);
  view.setUint8(0, b[offset + 0]);
  view.setUint8(1, b[offset + 1]);
  view.setUint8(2, b[offset + 2]);
  view.setUint8(3, b[offset + 3]);
  return Math.round(view.getFloat32(0, false) * 1000) / 1000;
}

function bytesToInt24BE(b, offset) {
  var val = (b[offset] << 16) | (b[offset + 1] << 8) | b[offset + 2];
  if (val & 0x800000) {
    val -= 0x1000000;
  }
  return val;
}

function decodeUplink(input) {
  var b = input.bytes;
  var p = input.fPort;

  // FPort 1 = Zdravy odpocet (4 B: total_kwh), FPort 10 = Degradovany odpocet (4 B: total_kwh)
  if ((p === 1 || p === 10) && b.length >= 4) {
    return {
      data: {
        total_kwh: bytesToFloat32BE(b, 0),
        degraded:  (p === 10)
      }
    };
  }

  // FPort 3 = Diagnosticky kod poruchy (max. 1x za 24 h)
  if (p === 3 && b.length >= 2) {
    var code = b[0], sub = b[1];
    var map = {
      0x01: "MODBUS_TIMEOUT",
      0x02: "MODBUS_INVALID_FRAME",
      0x03: "MODBUS_EXCEPTION",
      0x04: "MODBUS_INVALID_VALUE",
      0x10: "FRAM_I2C_ERROR",
      0x11: "FRAM_VERIFY_ERROR",
      0x20: "POWER_UNDERVOLTAGE",
      0x21: "POWER_OVERVOLTAGE",
      0x30: "LOW_POWER_FACTOR"
    };
    var out = {
      error_code: code,
      error_subcode: sub,
      error_name: map[code] || "UNKNOWN_ERROR"
    };
    if (code === 0x20 || code === 0x21) {
      out.vsys_volts = sub / 10.0;
    }
    if (code === 0x30) {
      out.cos_phi = sub / 100.0;
    }
    return { data: out };
  }

  // FPort 4 = Rozsireny status uzla + odberu (9 B: odpoved na D001 alebo potvrdenie rele)
  if (p === 4 && b.length >= 9) {
    var f = b[1];
    var pwrW = (b[7] << 8) | b[8];
    return {
      data: {
        vsys_min_v: b[0] / 10.0,
        fram_ok: (f & 0x01) !== 0,
        rs485_ok: (f & 0x02) !== 0,
        power_ok: (f & 0x04) !== 0,
        edition: (f & 0x08) ? "INDUSTRY" : "STANDARD",
        activation: (f & 0x10) ? "OTAA" : "ABP",
        cosphi_ok: (f & 0x20) !== 0,
        debug_mode: (f & 0x40) !== 0,
        relays_pending: (f & 0x80) !== 0,  // [AUDIT N1] relay_mask je požadovaná, relé ešte nezopnuté (podpätie)
        relay_mask: b[2],
        fram_slot: b[3] & 0x3F,
        fram_round: (b[3] & 0x80) ? "NEPARNE" : "PARNE",
        coax_comp_db: b[4],
        last_error: b[5],
        cos_phi: b[6] / 100.0,
        power_w: pwrW
      }
    };
  }

  // FPort 11 = Staticka GPS poloha instalacie (9 B)
  if (p === 11 && b.length >= 9) {
    var lat = Math.round((bytesToInt24BE(b, 0) / 10000.0) * 1000000) / 1000000;
    var lon = Math.round((bytesToInt24BE(b, 3) / 10000.0) * 1000000) / 1000000;
    var alt = Math.round((bytesToInt24BE(b, 6) / 100.0) * 10) / 10;
    return {
      data: {
        latitude: lat,
        longitude: lon,
        altitude: alt,
        location: {
          latitude: lat,
          longitude: lon,
          altitude: alt
        }
      }
    };
  }

  return { errors: ["Neznamy FPort alebo dlzka dat"] };
}

function encodeDownlink(input) {
  var d = input.data;
  if (d.diag === 1) {
    return { fPort: 1, bytes: [0xD0, 0x01] };
  }
  if (d.gps === 1) {
    return { fPort: 1, bytes: [0xD0, 0x02] };
  }
  if (d.debug === 1) {
    return { fPort: 1, bytes: [0xD0, 0x11] };
  }
  if (d.debug === 0) {
    return { fPort: 1, bytes: [0xD0, 0x10] };
  }
  if (d.set_gps && typeof d.set_gps.lat === "number" && typeof d.set_gps.lon === "number") {
    var latM = Math.round(d.set_gps.lat * 1000000);
    var lonM = Math.round(d.set_gps.lon * 1000000);
    var altM = Math.round(typeof d.set_gps.alt === "number" ? d.set_gps.alt : 0);
    return {
      fPort: 1,
      bytes: [
        0xD0, 0x20,
        (latM >> 24) & 0xFF, (latM >> 16) & 0xFF, (latM >> 8) & 0xFF, latM & 0xFF,
        (lonM >> 24) & 0xFF, (lonM >> 16) & 0xFF, (lonM >> 8) & 0xFF, lonM & 0xFF,
        (altM >> 8) & 0xFF, altM & 0xFF
      ]
    };
  }
  if (typeof d.mask === "number") {
    return { fPort: 1, bytes: [0xAF, d.mask & 0xFF] };
  }
  if (typeof d.relay === "number" && d.relay >= 1 && d.relay <= 8) {
    var cmd = 0xA0 + d.relay;
    var val = d.state ? cmd : 0x00;
    return { fPort: 1, bytes: [cmd, val] };
  }
  return { errors: ["Neplatny JSON prikaz"] };
}
