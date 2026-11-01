# liborchard

Behavior trees for microcontrollers and embedded systems, in plain C.

A behavior tree describes what an agent should do as a tree of small decisions:
check this, then do that, otherwise fall back to something else. Orchard runs these
trees on anything from a Cortex-M0+ under Zephyr to a Linux or QNX system. You write
the leaves in C (a condition that reads a button, an action that drives an LED) and
describe how they fit together in a tree file. Change the file and reload it, and the
device behaves differently, without rebuilding the firmware.


\htmlonly
<div style="position: relative; aspect-ratio: 16 / 9; margin: 1rem 0;">
<iframe src="https://www.youtube-nocookie.com/embed/n100ltEnRn4" title="YouTube video" style="position: absolute; inset: 0; width: 100%; height: 100%; border: 0;" allow="accelerometer; clipboard-write; encrypted-media; gyroscope; picture-in-picture; web-share"     referrerpolicy="strict-origin-when-cross-origin" allowfullscreen></iframe>
</div>
\endhtmlonly

## Background

\orchardtree figures/trees/simple.json "Simple tree"




In an usual development cycle for AI there are two sides:

- Designer: they design how the agent (Robot, NPC, Automa, etc..) is supposed to behave. Their focus is on the big picture, not on how the AI is implemented via code.

- Programmer: they possess the technical knowledge to implement the desired behavior.


\image html figures/feedback_loop.png "Usual development process"
\image latex figures/feedback_loop.png "Usual development process" width=\50%



Orchard allow the programmer to create an efficient programming workflow for the designer: given the list of implemented leaves it's possible to recreate the tree illustrated above via JSON:


\include figures/trees/simple.json


This, together with a small footprint and portable design allows for embedding from the smallest 32-bit microcontrollers (via the Zephyr RTOS) to the most common Linux distroes (and other POSIX compliant OS like QNX)


<!-- \latexonly
Video: \href{https://www.youtube.com/watch?v=n100ltEnRn4}{youtube.com/watch?v=n100ltEnRn4}
\endlatexonly -->
