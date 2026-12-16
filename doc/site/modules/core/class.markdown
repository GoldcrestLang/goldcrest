^title Class Class

A class is an object as well, and this is the class of it: what `Num`, `String` and
the classes you define yourself have in common. [Here](../../classes.html) is a
friendly introduction.

## Methods

### **attributes**

The [attributes](../../classes.html#attributes) of the class and its methods that
are marked to be there at runtime, or `null` if there are none.

### **name**

The name of the class.

### **supertype**

The superclass of this class.

<pre class="snippet">
class Crustacean {}
class Crab is Crustacean {}

System.print(Crab.supertype) //> Crustacean
</pre>

A class with no explicit superclass implicitly inherits Object:

<pre class="snippet">
System.print(Crustacean.supertype) //> Object
</pre>

Object forms the root of the class hierarchy and has no supertype:

<pre class="snippet">
System.print(Object.supertype) //> null
</pre>

### **toString**

The name of the class.
