//! Signal-rate processing.
//!
//! A separate world from the rest of this crate, and deliberately a small one.
//! Everything else here talks to the engine by name -- properties, methods,
//! values -- and every one of those calls allocates. Inside the device
//! callback an allocation is a dropout, so nothing from over there is reachable
//! from in here: no engine objects, no scene, no logging. What arrives is
//! numbers, and what leaves is numbers.
//!
//! That restriction is why Rust is the only language allowed in this position.
//! It is not that Rust is fast; it is that it has nothing that decides on its
//! own to stop the world.
//!
//! ```ignore
//! use phantom::prelude::*;
//!
//! #[ph::audio]
//! pub struct Gain;
//!
//! impl AudioProcessor for Gain {
//!     fn process(&mut self, block: &mut AudioBlock) {
//!         let gain = block.param(0).unwrap_or(1.0);
//!         for channel in 0..block.channels() {
//!             let (input, output) = block.channel_mut(channel);
//!             for (out, inp) in output.iter_mut().zip(input) {
//!                 *out = *inp * gain;
//!             }
//!         }
//!     }
//! }
//! ```

use std::collections::HashMap;
use std::sync::Mutex;

/// The shape a processor will run at, given once before any block.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct AudioSetup {
    pub sample_rate: i32,
    pub block_size: i32,
    pub input_channels: i32,
    pub output_channels: i32,
}

/// One block, planar. Channels are separate slices because that is what every
/// DSP wants; the engine interleaves once, at the device.
pub struct AudioBlock<'a> {
    input: &'a [*const f32],
    output: &'a [*mut f32],
    frames: usize,
    params: &'a [f32],
}

impl<'a> AudioBlock<'a> {
    /// Channels that have both a source and a destination.
    pub fn channels(&self) -> usize {
        self.input.len().min(self.output.len())
    }

    pub fn input_channels(&self) -> usize {
        self.input.len()
    }

    pub fn output_channels(&self) -> usize {
        self.output.len()
    }

    pub fn frames(&self) -> usize {
        self.frames
    }

    /// A parameter the node published, or None when it declared fewer.
    pub fn param(&self, index: usize) -> Option<f32> {
        self.params.get(index).copied()
    }

    /// One channel's input and output. Separate slices, never the same memory:
    /// the engine gives a processor distinct buses precisely so that reading
    /// while writing cannot happen.
    pub fn channel_mut(&mut self, channel: usize) -> (&[f32], &mut [f32]) {
        // Safety: the engine guarantees each pointer addresses `frames`
        // samples for the length of the call, and that input and output buses
        // do not overlap.
        unsafe {
            (
                std::slice::from_raw_parts(self.input[channel], self.frames),
                std::slice::from_raw_parts_mut(self.output[channel], self.frames),
            )
        }
    }

    /// One output channel on its own, for a processor that generates rather
    /// than transforms.
    pub fn output_mut(&mut self, channel: usize) -> &mut [f32] {
        unsafe { std::slice::from_raw_parts_mut(self.output[channel], self.frames) }
    }
}

/// What a signal class implements.
///
/// `process` runs on the audio thread. Allocating, locking, or panicking in it
/// are all the same mistake wearing different clothes.
pub trait AudioProcessor: Send + 'static {
    fn prepare(&mut self, setup: &AudioSetup) {
        let _ = setup;
    }
    fn process(&mut self, block: &mut AudioBlock);
    fn reset(&mut self) {}
}

type Factory = fn() -> Box<dyn AudioProcessor>;

static FACTORIES: Mutex<Option<HashMap<String, Factory>>> = Mutex::new(None);

/// Called from a library constructor the macro emits. Not for hand use.
pub fn register_processor(class_name: &str, factory: Factory) {
    let mut guard = FACTORIES.lock().unwrap_or_else(|e| e.into_inner());
    guard
        .get_or_insert_with(HashMap::new)
        .insert(class_name.to_string(), factory);
}

pub(crate) fn factory_for(class_name: &str) -> Option<Factory> {
    let guard = FACTORIES.lock().unwrap_or_else(|e| e.into_inner());
    guard.as_ref().and_then(|map| map.get(class_name).copied())
}

/// The live state behind the engine's opaque pointer: the processor, and the
/// pointer tables reused across blocks so that calling one allocates nothing.
pub(crate) struct ProcessorState {
    pub processor: Box<dyn AudioProcessor>,
    input: Vec<*const f32>,
    output: Vec<*mut f32>,
}

impl ProcessorState {
    pub fn new(processor: Box<dyn AudioProcessor>) -> Self {
        Self {
            processor,
            input: Vec::new(),
            output: Vec::new(),
        }
    }

    /// # Safety
    /// Called only from the exported ph_audio_process with the engine's own
    /// pointers, which are valid for the length of that call.
    pub unsafe fn run(
        &mut self,
        input: *const *const f32,
        input_channels: i32,
        output: *const *mut f32,
        output_channels: i32,
        frames: i32,
        params: *const f32,
        param_count: usize,
    ) {
        let inputs = input_channels.max(0) as usize;
        let outputs = output_channels.max(0) as usize;
        let frames = frames.max(0) as usize;

        self.input.clear();
        self.output.clear();
        if !input.is_null() {
            self.input
                .extend_from_slice(std::slice::from_raw_parts(input, inputs));
        }
        if !output.is_null() {
            self.output
                .extend_from_slice(std::slice::from_raw_parts(output, outputs));
        }

        let params = if params.is_null() {
            &[][..]
        } else {
            std::slice::from_raw_parts(params, param_count)
        };

        let mut block = AudioBlock {
            input: &self.input,
            output: &self.output,
            frames,
            params,
        };
        self.processor.process(&mut block);
    }
}
