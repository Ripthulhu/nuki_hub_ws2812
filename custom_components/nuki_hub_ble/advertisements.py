"""Decode the hub's bounded MQTT advertisement batches."""

from struct import Struct

_HEADER = Struct("<6sbHB")
_MAX_PAYLOAD = 31
_MAX_RECORDS = 24
_MAX_AGE_MS = 2000


def decode_batch(packet: bytes) -> list[tuple[str, int, int, bytes]]:
    """Return observations in reception order. Discard malformed batches."""
    if len(packet) > _MAX_RECORDS * (_HEADER.size + _MAX_PAYLOAD):
        return []
    offset = 0
    records = []
    while offset < len(packet):
        if len(records) == _MAX_RECORDS or len(packet) - offset < _HEADER.size:
            return []
        mac, rssi, age_ms, size = _HEADER.unpack_from(packet, offset)
        offset += _HEADER.size
        if (
            size > _MAX_PAYLOAD
            or offset + size > len(packet)
            or not -127 <= rssi <= 20
            or age_ms > _MAX_AGE_MS
        ):
            return []
        records.append((mac.hex(":").upper(), rssi, age_ms, packet[offset : offset + size]))
        offset += size
    return sorted(records, key=lambda record: record[2], reverse=True)
