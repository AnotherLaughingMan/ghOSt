from pathlib import Path
import struct
import zlib


ASSET_SIZE = 64
CHANNELS = 4


def paeth_predictor(left: int, above: int, upper_left: int) -> int:
    prediction = left + above - upper_left
    left_distance = abs(prediction - left)
    above_distance = abs(prediction - above)
    upper_left_distance = abs(prediction - upper_left)
    if left_distance <= above_distance and left_distance <= upper_left_distance:
        return left
    if above_distance <= upper_left_distance:
        return above
    return upper_left


def decode_rgba_png(path: Path) -> tuple[int, int, list[bytearray]]:
    data = path.read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError(f"Not a PNG file: {path}")

    offset = 8
    compressed = bytearray()
    width = height = bit_depth = color_type = interlace = 0
    while offset < len(data):
        chunk_length = struct.unpack_from(">I", data, offset)[0]
        chunk_type = data[offset + 4:offset + 8]
        chunk = data[offset + 8:offset + 8 + chunk_length]
        if chunk_type == b"IHDR":
            width, height, bit_depth, color_type, _, _, interlace = struct.unpack(
                ">IIBBBBB", chunk
            )
        elif chunk_type == b"IDAT":
            compressed.extend(chunk)
        elif chunk_type == b"IEND":
            break
        offset += chunk_length + 12

    if bit_depth != 8 or color_type != 6 or interlace != 0:
        raise ValueError("Logo converter expects a non-interlaced 8-bit RGBA PNG")

    stride = width * CHANNELS
    decoded = zlib.decompress(compressed)
    rows: list[bytearray] = []
    previous = bytearray(stride)
    offset = 0
    for _ in range(height):
        filter_type = decoded[offset]
        offset += 1
        row = bytearray(decoded[offset:offset + stride])
        offset += stride
        for index in range(stride):
            left = row[index - CHANNELS] if index >= CHANNELS else 0
            above = previous[index]
            upper_left = previous[index - CHANNELS] if index >= CHANNELS else 0
            if filter_type == 1:
                row[index] = (row[index] + left) & 0xFF
            elif filter_type == 2:
                row[index] = (row[index] + above) & 0xFF
            elif filter_type == 3:
                row[index] = (row[index] + ((left + above) // 2)) & 0xFF
            elif filter_type == 4:
                row[index] = (row[index] + paeth_predictor(left, above, upper_left)) & 0xFF
            elif filter_type != 0:
                raise ValueError(f"Unsupported PNG filter: {filter_type}")
        rows.append(row)
        previous = row
    return width, height, rows


def downsample_rgba(width: int, height: int, rows: list[bytearray]) -> bytes:
    if width % ASSET_SIZE != 0 or height % ASSET_SIZE != 0:
        raise ValueError(f"Logo dimensions must be divisible by {ASSET_SIZE}")

    block_width = width // ASSET_SIZE
    block_height = height // ASSET_SIZE
    block_pixels = block_width * block_height
    output = bytearray(ASSET_SIZE * ASSET_SIZE * CHANNELS)

    for target_y in range(ASSET_SIZE):
        for target_x in range(ASSET_SIZE):
            alpha_sum = 0
            red_sum = green_sum = blue_sum = 0
            for y in range(target_y * block_height, (target_y + 1) * block_height):
                row = rows[y]
                for x in range(target_x * block_width, (target_x + 1) * block_width):
                    pixel = x * CHANNELS
                    red, green, blue, alpha = row[pixel:pixel + CHANNELS]
                    alpha_sum += alpha
                    red_sum += red * alpha
                    green_sum += green * alpha
                    blue_sum += blue * alpha

            target = (target_y * ASSET_SIZE + target_x) * CHANNELS
            output[target + 3] = (alpha_sum + block_pixels // 2) // block_pixels
            if alpha_sum:
                output[target] = (red_sum + alpha_sum // 2) // alpha_sum
                output[target + 1] = (green_sum + alpha_sum // 2) // alpha_sum
                output[target + 2] = (blue_sum + alpha_sum // 2) // alpha_sum

    return bytes(output)


def main() -> None:
    repository_root = Path(__file__).resolve().parents[2]
    asset_directory = repository_root / "boot" / "kernel" / "stage0" / "assets"
    source = asset_directory / "Ghost-New-Modern-02.png"
    destination = asset_directory / "ghost_logo_64x64.rgba"
    width, height, rows = decode_rgba_png(source)
    destination.write_bytes(downsample_rgba(width, height, rows))
    print(f"Wrote {destination} ({ASSET_SIZE}x{ASSET_SIZE} RGBA)")


if __name__ == "__main__":
    main()
