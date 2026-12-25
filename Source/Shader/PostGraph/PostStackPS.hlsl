// グラフから作った Shader ができるまでの間と、ノードごとの小さい絵に使う。どんな並びでも動くが、番号で選ぶ分だけ遅い。
#include "PostStack.hlsli"

float4 main(PS_IN In) : SV_Target
{
    PostStack stack = BeginStack();
    [loop]
    for (int index = 0; index < (int) PostInfo.x; ++index)
    {
        PostOp op = PostOps[index];
        RunNode(stack, op, (int) op.Head.x, (int) op.Head.y, (int) op.Head.z, (int) op.Head.w, In.TexCoord, In.Position.xy);
    }
    return EndStack(stack);
}
