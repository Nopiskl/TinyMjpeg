# Linux V4L2 M2M encoder architecture

**English** | [简体中文](../../zh-CN/architecture/linux-v4l2-m2m.md)

The [TinyMjpeg driver](../../../linux/drivers/media/platform/tinymjpeg/tinymjpeg.c)
provides memory-to-memory YUYV-to-JPEG encoding through a single V4L2 video node.
Each file handle has two single-planar MMAP queues. The hardware processes one
frame at a time. In the [device tree example](../../../linux/devicetree/tinymjpeg.dtsi),
`tx` reads the source image and `rx` writes the JPEG.

## Driver components

| Component | Responsibilities |
| --- | --- |
| V4L2 video node | Negotiate raw and compressed formats and set Full mode quality through the [JPEG quality control](https://docs.kernel.org/userspace-api/media/v4l/ext-ctrls-jpeg.html) |
| Videobuf2 | Manage buffers, memory mappings and buffer completion states for both queues |
| V4L2 M2M | Select a buffer pair from the same instance and schedule the shared encoder |
| TinyMjpeg driver | Configure [frame parameters](control.md#per-frame-configuration), coordinate both DMA channels, check lengths and handle errors |
| DMAengine and the platform DMA driver | Read pixels from the source buffer, write the JPEG to the destination buffer and report each transfer result separately |

## Buffer ownership

| Queue | Format | When the application queues the buffer | When the driver returns it successfully |
| --- | --- | --- | --- |
| OUTPUT | `V4L2_PIX_FMT_YUYV` | Supply a tightly packed raw image. The stride in bytes is twice the width in pixels. | The read DMA transfer has finished and the source buffer is reusable |
| CAPTURE | `V4L2_PIX_FMT_JPEG` | Supply an empty buffer with enough capacity | The buffer contains a complete JPEG and `bytesused` gives its actual length |

Each open file handle has its own formats, quality setting and two buffer
queues. The driver tracks each source and destination pair in a job and
copies the source timestamp to the corresponding JPEG on completion.
Applications can queue buffers in advance. The driver manages queued buffers
until the application dequeues them.

CAPTURE inherits the colorspace, YCbCr encoding, quantization range and
transfer function from OUTPUT. The encoder preserves the input sample values.
For conventional JFIF display, convert the input to full-range BT.601 YUYV
before submission. Changing the format description alone leaves pixel values
unchanged.

## Scheduling an encode job

```mermaid
sequenceDiagram
    participant Q as V4L2 M2M
    participant D as TinyMjpeg driver
    participant E as Encoder
    participant W as Write DMA
    participant R as Read DMA
    Q->>D: Assign a buffer pair once both queues are streaming
    D->>E: Reset and set dimensions, quality and destination capacity
    D->>W: Prepare the destination buffer and start receiving
    D->>E: Enable pixel input
    D->>R: Start reading the source image
    par Source transfer
        R-->>D: Read result
    and JPEG transfer
        W-->>D: Writeback result
    end
    D->>E: Check STATUS, FLAGS, BYTES and FRAME_SIZE
    D-->>Q: Set payload length, return both buffers and finish the job
```

The read and write completion notifications can arrive in either order.
Both callbacks only record the transfer result and wake the worker.
`tmj_work` returns the buffer pair and finishes the job. While waiting, it
checks for hardware errors about every 10 ms. The per-frame timeout is
2 seconds. The encoder needs no dedicated completion interrupt.
`STATUS.frame_done` only indicates [encoding progress](control.md#completion-events).

## Length limits and error recovery

- **Before starting**, allocate buffers against the actual DMA device. Set
  both [`CAPACITY`](control.md#axi-wrapper-registers) and the receive descriptor
  length to the CAPTURE `sizeimage`. The receive channel must support
  variable-length packets.
- **After writeback**, check that both DMA transfers have completed, the
  final output beat has transferred, no errors occurred and
  `0 < BYTES = FRAME_SIZE ≤ CAPACITY`. If the receive callback reports
  nonzero residue, also verify the number of bytes written.
- **Insufficient capacity** causes the hardware to end the packet early and
  set `FLAGS[1]`. The compressed buffer returns with an error and `bytesused=0`.
  The application can release the buffers on both queues, increase CAPTURE
  `sizeimage` and allocate the buffers again.
- **On timeout, cancellation or transfer error**, stop both DMA channels,
  wait for the callbacks to finish and flush the incomplete frame. Finish
  the job exactly once, return unfinished buffers with an error and resume
  encoding with a new frame.
- **An input packet boundary error** sets `STATUS[2]` and stalls input.
  Discard the frame even if part of the JPEG has already reached memory.
  Stop both DMA channels before issuing a [data path soft reset](axi-stream.md#input-adapter).

## Verification

[QEMU co-simulation](../simulation/linux-v4l2-m2m.md#qemu-co-simulation) runs
the driver in the kernel and uses simulated DMA to check callback ordering,
buffer completion and error recovery. On the device, verify the actual range
of memory written, cache synchronization, sustained frame rate and latency.

## Interface references

[Kernel M2M scheduling API](https://docs.kernel.org/driver-api/media/v4l2-mem2mem.html) ·
[V4L2 buffers](https://docs.kernel.org/userspace-api/media/v4l/buffer.html) ·
[DMAengine client API](https://docs.kernel.org/driver-api/dmaengine/client.html)

[System architecture](README.md) · [AXI data path](axi-stream.md) · [Milestones](../Milestone.md)
