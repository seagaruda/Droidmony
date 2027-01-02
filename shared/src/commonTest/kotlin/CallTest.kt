package droidmony

import kotlin.test.*

class CallTest {
    @Test fun aCall() { val c = Call.read("app=com.example.talk\nname=A = B\nnumber=123\nvideo=1\n")!!; assertEquals("com.example.talk", c.app); assertEquals("A = B", c.who); assertTrue(c.video) }
    @Test fun withoutAName() { val c = Call.read("number=123\nvideo=0\n")!!; assertEquals("123", c.who); assertEquals("", c.app); assertFalse(c.video) }
    @Test fun half() { assertNull(Call.read("app=com.example.talk\nna")); assertNull(Call.read("")) }
    @Test fun names() { assertTrue(Call.named("1")); assertFalse(Call.named("1.new")); assertFalse(Call.named("do")); assertFalse(Call.named("")) }
}
