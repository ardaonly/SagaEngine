// SPDX-License-Identifier: MPL-2.0
namespace SagaEngine.Scripting;

public abstract partial class SagaScript
{
    private ScriptAudio? audio;
    private ScriptMixer? mixer;

    /// <summary>Music, volumes, nearby sounds and speech (com.saga.audio high level).</summary>
    protected ScriptAudio Audio => audio ??= new ScriptAudio(this);

    /// <summary>Live changes to single sounds and groups (com.saga.audio low level).</summary>
    protected ScriptMixer Mixer => mixer ??= new ScriptMixer(this);
}
